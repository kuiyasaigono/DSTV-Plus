/* Bounded 1-seg caption receiver and a small ARIB STD-B24 text renderer.
 * All state is per channel except the user's choice of screen.
 * No waiting for the tuner in the playback loop. No text or bitmaps in logs.
 */
#include <string.h>
#include "player.h"
#include "captions.h"
#include "ui.h"

enum { ROWS=3, CELLS=30, HEIGHT=19, MAXQ=8, MAX_PACKET=1024, GLYPHS_JP=96+94*94,
       BEGIN_WORD=0x0634, NEGATIVE=0x0644 };
enum { IDLE, HEADER, BODY, DRAIN, DISABLED };
typedef struct {
    uint16_t glyph;
    uint8_t color,half;
} Cell;
typedef struct {
    Cell cells[ROWS][CELLS];
    uint8_t count[ROWS],width[ROWS],row;
} Page;
typedef struct {
    Page pg;
    uint32_t pts;
    uint64_t due,limit;
    bool timed;
} Cue;
typedef struct {
    unsigned channel,state,used,size,pad,code,ack,remain;
    uint32_t packet[MAX_PACKET/4],firstHeader;
    uint64_t next,deadline,expiry,lastPts;
    unsigned reads,queries,empty,neg,ok,malformed,busErr,stall,peak,bytes,unknown;
    unsigned videoHeaders,clocks,clockSteps,aligned,fallback,packets,management,second;
    unsigned statements,draws,clears,toggles,glyphs,drcs,unsupported,trim,drops,duplicate;
    unsigned head,count,revision,lines,disabled,rasterUs,crcWarn;
    uint32_t videoPts,recentPts,signature;
    bool clockValid,haveSig,dirty;
    Page draft;
    Cue queue[MAXQ];
    uint32_t custom[96][16];
    bool loaded[96];
} Receiver;
static Receiver cc;
static unsigned placement,preferred;
static uint16_t currentGlyphs[ROWS*CELLS];
static unsigned currentCount;
static uint8_t rowLength[ROWS];
static bool receiving(void){return placement!=CC_OFF || rec_capturing();}
void cc_snapshot(TVText *out){
    const Programme *p=station(cc.channel)->programme;
    out->event=p->valid?(uint16_t)p->id:0;
    out->genre=p->valid && p->genre<12?p->genre:12;
    out->minor=p->valid && p->subPlusOne && p->subPlusOne<=16?p->subPlusOne-1:16;
    out->count=currentCount;
    if(currentCount){
        memcpy(out->rows,rowLength,ROWS);
        memcpy(out->text,currentGlyphs,currentCount*2);
    }else memset(out->rows,0,ROWS);
}
/* Only the caption actually on screen is visible to the companion.
 * Downloaded bitmaps have no safe textual equivalent. */
const uint16_t *cc_glyphs(unsigned *len){
 *len=placement==CC_OFF || !cc.lines?0:currentCount;
 return currentGlyphs;
}
extern const uint16_t _binary_caption_bin_start[];
static uint32_t canvas[ROWS*HEIGHT*128] __attribute__((aligned(32)));
static const unsigned tint[8]={0x739c,0x295f,0x37ea,0x23ff,0x7e91,0x7dff,0x7fe8,0x7fff};
static uint16_t ink[8][4];
static uint64_t ticks_ms(unsigned ms){return ((uint64_t)LIVE_TPS*ms+999)/1000;}
static unsigned micros(uint64_t t){return (unsigned)(t*1000000/LIVE_TPS);}
static unsigned u24(const uint8_t *p){return (p[0]<<16)|(p[1]<<8)|p[2];}
static unsigned u16(const uint8_t *p){return (p[0]<<8)|p[1];}
static unsigned sample16(const uint32_t *p,unsigned n){return (p[n>>1]>>(16*(n&1)))&65535;}
static unsigned at(unsigned i){return (cc.head+i)%MAXQ;}
static void init_ink(void) {
    for(unsigned i=0;i<8;i++)for(unsigned n=0;n<4;n++) {
        unsigned c=0x8000;
        for(unsigned b=0;b<15;b+=5) {
            unsigned a=(0x1841>>b)&31,v=(tint[i]>>b)&31;
            c|=((v*n+a*(3-n)+1)/3)<<b;
        }
        ink[i][n]=(uint16_t)c;
    }
}
void cc_reset(void) {placement=preferred;init_ink();}
void cc_begin(unsigned channel) {
    memset(&cc,0,sizeof(cc));currentCount=0;
    cc.channel=channel;
    guide_begin(channel);
}
unsigned cc_position(void){return placement;}
unsigned cc_revision(void){return cc.revision;}
unsigned cc_pages(void){return cc.draws;}
unsigned cc_errors(void){return cc.busErr+cc.stall+cc.malformed;}
unsigned cc_rows(void){return cc.lines*HEIGHT;}
const uint32_t *cc_pixels(void){return canvas;}
void cc_menu(void) {preferred=placement=(placement+1)%3;}
void cc_change(void) {
    placement=(placement+1)%3;
    ++cc.toggles;
    ++cc.revision;
    if(placement==CC_OFF) {
        cc.lines=0;
        if(!rec_capturing()){
            currentCount=cc.count=0;
            cc.haveSig=false;
        }
    }
    log_event("CC_MODE ch=%u screen=%u shown=%u",cc.channel,placement,cc.draws);
}

/* The first video sector carries repeated RGB555 samples. Look for
 * the sync pulse, 8 flags and a 32-bit little-bit-order video clock.
 * Reject incomplete groups and use arrival timing when unavailable. */
/* The capture watchdog also needs the video timebase with text hidden. */
uint64_t cc_last_clock(void){return cc.clockSteps?cc.lastPts:0;}
void cc_video(const uint32_t *h) {
    unsigned p=0;
    while(p<47 && (sample16(h,p)&31u)<8)++p;
    unsigned w=(p+1)/8;
    if(w<3 || w>5 || p+42*w>256)return;
    for(unsigned i=0;i<2*w;i++) {
        unsigned v=sample16(h,p++)&31;
        if(i<w?v<8:v>8)return;
    }
    uint32_t pts=0;
    for(unsigned i=0;i<40;i++) {
        unsigned v=sample16(h,p++);
        for(unsigned j=1;j<w;j++)if(sample16(h,p++)!=v)return;
        if(i>=8 && (v&31)<=8)pts|=1u<<(i-8);
    }
    ++cc.videoHeaders;
    if(!pts || pts==UINT32_MAX)return;
    uint32_t delta=pts-cc.videoPts;
    if(!cc.clocks || delta) {
        cc.lastPts=stream_ticks();
        if(cc.clocks && delta<360000u) {
            ++cc.clockSteps;
            cc.clockValid=true;
        } else cc.clockValid=false;
        cc.videoPts=pts;
        ++cc.clocks;
    }
}
static bool clock_ok(uint64_t now) {
    return cc.clockValid && now>=cc.lastPts && now-cc.lastPts<LIVE_TPS;
}
static void enqueue(uint32_t pts,unsigned delay) {
    if(cc.count==MAXQ){++cc.drops;return;}
    Cue *cue=&cc.queue[at(cc.count++)];
    cue->pg=cc.draft;
    uint64_t now=stream_ticks();
    cue->pts=pts+delay*90u;
    int32_t gap=(int32_t)(pts-cc.videoPts);
    cue->timed=pts && clock_ok(now) && gap>=-180000 && gap<=540000;
    cue->due=now+ticks_ms(135+delay);
    cue->limit=cue->due+ticks_ms(6000);
    if(cue->timed)++cc.aligned;else ++cc.fallback;
}
/* Rasterise once per new caption. Only the small prepared strip is
 * copied to the inactive upper page or to the lower status panel. */
/* A 192px copy leaves the remote's control strip unobstructed. Short
 * captions stay at 1:1. Only downsample long lines, once per subtitle.
 * The original canvas is still used for the upper screen and history. */
static uint16_t lowerCanvas[ROWS*HEIGHT*192] __attribute__((aligned(4)));
static void lower_row(unsigned row,bool wide){
    const uint16_t *src=(const uint16_t*)canvas+row*256;
    uint16_t *dst=lowerCanvas+row*192;
    for(unsigned j=0;j<HEIGHT;j++,src+=256,dst+=192){
        if(!wide){memcpy(dst,src+32,384);continue;}
        for(unsigned i=0;i<64;i++){
            unsigned a=src[i*4+1],b=src[i*4+2];
            dst[i*3]=src[i*4];
            dst[i*3+1]=(a&b)+(((a^b)&0x7bde)>>1);
            dst[i*3+2]=src[i*4+3];
        }
    }
}
void cc_lower_blit(uint16_t *dest){
    for(unsigned j=0;j<cc_rows();j++)
        memcpy(dest+j*256,lowerCanvas+j*192,384);
}
/* Live and replay never use the shared strip simultaneously. Replay
 * deliberately leaves the receiver state and placement alone. */
static void paint_page(const Page *pg,unsigned rows,bool live){
    for(unsigned i=0;i<rows*HEIGHT*128;i++)canvas[i]=0x98419841u;
    unsigned y=1;
    for(unsigned r=0;r<ROWS;r++) {
        if(!pg->count[r])continue;
        unsigned x=128-pg->width[r]*4;
        for(unsigned n=0;n<pg->count[r];n++) {
            Cell g=pg->cells[r][n];
            unsigned width=g.half?8:16;
            const uint16_t *pal=ink[g.color&7];
            for(unsigned j=0;j<16;j++) {
                uint32_t bits;
                if(g.glyph>=GLYPHS_JP)bits=cc.custom[g.glyph-GLYPHS_JP][j];
                else {
                    const uint16_t *q=_binary_caption_bin_start+(JP_ATLAS-JP_INDEX)+_binary_caption_bin_start[g.glyph]*32+j*2;
                    bits=q[0]|((uint32_t)q[1]<<16);
                }
                uint32_t *dst=canvas+(y+j)*128+x/2;
                for(unsigned k=0;k<width;k+=2) {
                    unsigned a=bits&3,b=(bits>>2)&3;
                    if(width==8) {
                        a=(a+b+1)/2;
                        b=(((bits>>4)&3)+((bits>>6)&3)+1)/2;
                        bits>>=8;
                    } else bits>>=4;
                    dst[k/2]=pal[a]|((uint32_t)pal[b]<<16);
                }
            }
            x+=width;
        }
        if(live)lower_row(y-1,pg->width[r]>24);
        y+=HEIGHT;
    }
}

unsigned cc_replay_strip(const TVText *text) {
    if(!text->count)return 0;
    if(!ink[7][3])init_ink();
    Page page={0};
    unsigned pos=0,rows=0;
    for(unsigned r=0;r<ROWS;r++){
        unsigned n=text->rows[r];
        if(!n)continue;
        if(n>CELLS || pos+n>text->count || pos+n>90)return 0;
        page.count[r]=n;
        /* TV23 stores row breaks, not downloadable fonts or styles.
         * Prefer full cells for Japanese. Fit even long half-width rows. */
        unsigned wide=CELLS-n;
        for(unsigned i=0;i<n;i++){
            unsigned id=text->text[pos++];
            if(id>=GLYPHS_JP)id=95; /* white square */
            bool half=id<95 || !wide;
            if(!half)--wide;
            page.cells[r][i]=(Cell){id,7,half};
            page.width[r]+=half?1:2;
        }
        ++rows;
    }
    if(pos!=text->count)return 0;
    paint_page(&page,rows,false);
    return rows*HEIGHT;
}

static void raster(const Page *pg) {
    unsigned rows=0;
    for(unsigned r=0;r<ROWS;r++)if(pg->count[r])++rows;
    currentCount=0;
    for(unsigned r=0;r<ROWS;r++){
        rowLength[r]=pg->count[r];
        for(unsigned n=0;n<pg->count[r];n++)currentGlyphs[currentCount++]=pg->cells[r][n].glyph;
    }
    cc.lines=placement==CC_OFF?0:rows;
    if(!rows){++cc.clears;return;}
    if(placement==CC_OFF)return;
    paint_page(pg,rows,true);
    ++cc.draws;
}
void cc_present(void) {
    if(!receiving()){
        if(currentCount || cc.count || cc.haveSig){currentCount=cc.count=0;cc.haveSig=false;}
        return;
    }
    if(!cc.count && !currentCount)return;
    uint64_t now=stream_ticks();
    const Page *show=NULL;
    while(cc.count) {
        Cue *q=&cc.queue[cc.head];
        if(q->timed && clock_ok(now) && now<q->limit) {
            if((int32_t)(q->pts-cc.videoPts)>0)break;
        } else if(now<q->due)break;
        show=&q->pg;
        --cc.count;
        cc.head=at(1);
    }
    if(show) {
        raster(show);
        unsigned cost=micros(stream_ticks()-now);
        if(cost>cc.rasterUs)cc.rasterUs=cost;
        if(placement!=CC_OFF)++cc.revision;
        cc.expiry=now+12u*LIVE_TPS;
    } else if(currentCount && now>=cc.expiry && !cc.count) {
        cc.lines=currentCount=0;
        ++cc.clears;
        if(placement!=CC_OFF)++cc.revision;
    }
}

static void newline(void) {
    if(cc.draft.row+1<ROWS)++cc.draft.row;
    else {
        Page *p=&cc.draft;
        memmove(p->cells,p->cells+1,(ROWS-1)*sizeof(p->cells[0]));
        for(unsigned r=1;r<ROWS;r++) {
            p->width[r-1]=p->width[r];p->count[r-1]=p->count[r];
        }
        p->width[ROWS-1]=p->count[ROWS-1]=0;
        ++cc.trim;
    }
}
static void put_char(unsigned g,unsigned color,bool half) {
    Page *p=&cc.draft;
    if(p->width[p->row]+(half?1:2)>CELLS)newline();
    unsigned r=p->row;
    if(g>=GLYPHS_JP+96)g=95;
    p->cells[r][p->count[r]++]=(Cell){(uint16_t)g,(uint8_t)color,(uint8_t)half};
    p->width[r]+=half?1:2;
    cc.dirty=true;
    ++cc.glyphs;
}
/* Common one-seg downloadable 1- and 2-bit glyphs, scaled to 16x16.
 * Invalid lengths cannot cross a data unit boundary. */
static bool custom_glyphs(const uint8_t *p,unsigned n) {
    if(!n)return false;
    unsigned codes=*p++;--n;
    while(codes--) {
        if(n<3)return false;
        unsigned code=p[1]&127,fonts=p[2];
        p+=3;n-=3;
        for(unsigned f=0;f<fonts;f++) {
            if(n<4 || (p[0]&15)>1)return false;
            unsigned bpp=p[1]==0?1:p[1]<=2?2:0,w=p[2],h=p[3];
            if(!w || !h || !bpp)return false;
            unsigned bytes=(w*h*bpp+7)/8;
            p+=4;n-=4;
            if(bytes>n)return false;
            if(!f && code>=33 && code<=126) {
                for(unsigned y=0;y<16;y++) {
                    uint32_t bits=0;
                    for(unsigned x=0;x<16;x++) {
                        unsigned bit=((y*h/16)*w+x*w/16)*bpp;
                        unsigned level=p[bit>>3]>>(8-bpp-(bit&7));
                        bits|=(uint32_t)(bpp==1?3*(level&1):level&3)<<(x*2);
                    }
                    cc.custom[code-32][y]=bits;
                }
                cc.loaded[code-32]=true;
                ++cc.drcs;
            }
            p+=bytes;n-=bytes;
        }
    }
    return true;
}
typedef struct {unsigned color,delay;bool half,ascii;} Style;
static bool text_unit(const uint8_t *p,unsigned n,uint32_t pts,Style *s) {
    for(unsigned i=0;i<n;i++) {
        unsigned c=p[i];
        if(c>=0xa1 && c<=0xfe) {
            if(++i==n || p[i]<0xa1 || p[i]>0xfe)return false;
            put_char(96+(c-0xa1)*94+p[i]-0xa1,s->color,s->half);
        } else if(c>=33 && c<=126) {
            unsigned id=c-32;
            if(!s->ascii && cc.loaded[id])put_char(GLYPHS_JP+id,s->color,s->half);
            else put_char(id,s->color,true);
        } else if(c>=0x80 && c<=0x87)s->color=c&7;
        else switch(c) {
            case 0:case 7:case 0x7f:case 0xff:break;
            case 0x0c:
                memset(&cc.draft,0,sizeof(cc.draft));
                s->half=false;s->color=7;
                cc.dirty=true;
                break;
            case 0x0a:case 0x0d:if(cc.draft.count[cc.draft.row])newline();break;
            case 0x0e:s->ascii=true;break;
            case 0x0f:s->ascii=false;break;
            case 0x16:if(++i==n)return false;break;
            case 0x1c:
                if(i+2>=n)return false;
                if(cc.draft.count[cc.draft.row])newline();
                i+=2;break;
            case 0x1b:
                if(++i==n)return false;
                while(i<n && p[i]>=0x20 && p[i]<0x30)++i;
                if(i==n)return false;
                break;
            case 0x20:case 0xa0:case 0x09:put_char(0,s->color,s->half);break;
            case 0x88:case 0x89:s->half=true;break;
            case 0x8a:s->half=false;break;
            case 0x90:
                if(++i==n)return false;
                if(p[i]==0x20){if(++i==n)return false;}
                else if((p[i]&0xf8)==0x40)s->color=p[i]&7;
                break;
            case 0x8b:case 0x91:case 0x93:case 0x94:case 0x97:case 0x98:
                if(++i==n)return false;
                break;
            case 0x92:
                if(++i==n)return false;
                if(p[i]==0x20 && ++i==n)return false;
                break;
            case 0x9b:
                while(++i<n && (p[i]<0x40 || p[i]>0x7e)){}
                if(i==n)return false;
                break;
            case 0x9d:
                if(i+2>=n)return false;
                if(p[i+1]==0x20) {
                    if(cc.dirty){enqueue(pts,s->delay);cc.dirty=false;}
                    s->delay+=100*(p[i+2]&63);
                    if(s->delay>12000)s->delay=12000;
                }
                i+=2;break;
            default:++cc.unsupported;break;
        }
    }
    return true;
}
/* Packet layout: 5 bytes of tuner timing, PES private prefix, group
 * header, group body, CRC16. Only a complete primary-language group
 * may publish a page. The CRC is diagnostic for this experimental wire format. */
static bool decode(const uint8_t *p,unsigned n) {
    if(n<15)return false;
    uint32_t pts=p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
    p+=5;n-=5;
    unsigned skip=3;
    if((p[0]==0x80 || p[0]==0x81) && p[1]==0xff && (p[2]&15)+3u+7u<=n) {
        unsigned ext=(p[2]&15)+3;
        if(ext>3 && ext+7+u16(p+ext+3)==n)skip=ext;
    }
    p+=skip;n-=skip;
    if(n<7 || p[1] || p[2] || u16(p+3)+7u!=n)return false;
    unsigned group=p[0]>>2;
    if((group&31)>8)return false;
    ++cc.packets;
    if((group&31)==0){++cc.management;return true;}
    if((group&31)!=1){++cc.second;return true;}
    uint32_t sig=0;
    unsigned crc=65535;
    for(unsigned i=0;i<n;i++) {
        sig=(sig*33)^p[i];
        crc^=(unsigned)p[i]<<8;
        for(unsigned k=0;k<8;k++)crc=((crc<<1)^((crc&0x8000)?0x1021:0))&65535;
    }
    if(crc)++cc.crcWarn;
    if(cc.haveSig && cc.signature==sig && cc.recentPts==pts){++cc.duplicate;return true;}
    n-=7;p+=5;
    if(n<4)return false;
    unsigned tmd=*p>>6,offset=(tmd==1 || tmd==2)?6:1;
    if(offset+3>n)return false;
    unsigned size=u24(p+offset);
    if(size>n-offset-3)return false;
    p+=offset+3;
    for(unsigned j=0;j<size;) {
        if(size-j<5 || p[j]!=31)return false;
        unsigned bytes=u24(p+j+2);
        if(bytes>size-j-5)return false;
        j+=5+bytes;
    }
    memset(&cc.draft,0,sizeof(cc.draft));
    cc.dirty=false;
    Style style={7,0,false,false};
    unsigned saved=cc.count;
    for(unsigned j=0;j<size;) {
        unsigned kind=p[j+1],bytes=u24(p+j+2);
        const uint8_t *body=p+j+5;
        if(kind==0x20) {
            if(!text_unit(body,bytes,pts,&style)){cc.count=saved;return false;}
            ++cc.statements;
        } else if(kind==0x30 || kind==0x31) {
            if(!custom_glyphs(body,bytes))++cc.unsupported;
        } else ++cc.unsupported;
        j+=5+bytes;
    }
    if(cc.dirty)enqueue(pts,style.delay);
    cc.signature=sig;cc.recentPts=pts;cc.haveSig=true;
    return true;
}

/* Each request is the same one-seg caption poll. Header is packed
 * little-endian with a big-endian length. The receiver counts bytes.
 * Payload uses whole words, then separate bytes for tail and padding. */
static void disable_link(unsigned reason) {
    cc.state=DISABLED;
    cc.disabled=reason;
    if(reason==2)++cc.stall;else ++cc.busErr;
    log_event("CC_SUSPEND ch=%u reason=%u code=%04X bytes=%u pending=%u",
              cc.channel,reason,cc.code,cc.used,cc.remain);
}
bool cc_idle(void){return cc.state==IDLE && !guide_busy();}
static void complete_reply(void) {
    if(cc.code==BEGIN_WORD && cc.size<=MAX_PACKET) {
        ++cc.ok;cc.bytes+=cc.size;
        if(receiving() && !decode((const uint8_t*)cc.packet,cc.size)) {
            ++cc.malformed;
            if(cc.malformed<=2)log_event("CC_PARSE ch=%u size=%u status=%02X",cc.channel,cc.size,cc.ack);
        }
    } else if(cc.code==NEGATIVE) {
        ++cc.neg;
        if(cc.used && (((uint8_t*)cc.packet)[0]==3))++cc.empty;
    } else ++cc.unknown;
    cc.state=IDLE;
    cc.next=stream_ticks()+ticks_ms(cc.code==BEGIN_WORD?75:150);
    if(cc.unknown>=3)disable_link(4);
}
static void step_link(bool permit_request,uint64_t now) {
    uint32_t n,v;
    if(cc.state==IDLE) {
        if(!permit_request || !receiving() || now<cc.next)return;
        if(!cc_count(&n)){disable_link(1);return;}
        if(n) {disable_link(3);return;}
        if(!cc_request()){disable_link(1);return;}
        ++cc.queries;
        cc.deadline=now+ticks_ms(900);
        cc.state=HEADER;
        cc.next=now+ticks_ms(1);
        return;
    }
    if(now>=cc.deadline){disable_link(2);return;}
    if(now<cc.next)return;
    if(!cc_count(&n) || n>4096){disable_link(1);return;}
    if(cc.state==HEADER) {
        if(n<5){cc.next=now+ticks_ms(2);return;}
        if(!cc_read(&v,true)){disable_link(1);return;}
        cc.code=v&65535;
        unsigned total=(v>>24)|((v>>8)&0xff00);
        if(!cc_read(&n,false)){disable_link(1);return;}
        cc.ack=n&255;
        if(!cc.firstHeader) {
            cc.firstHeader=v;
            log_event("CC_REPLY ch=%u head=%08lX length=%u status=%02X",
                      cc.channel,(unsigned long)v,total,cc.ack);
        }
        if(total<5 || total>4096){disable_link(3);return;}
        cc.size=total-5;
        cc.pad=(4-(total&3))&3;
        cc.used=0;
        cc.remain=cc.size+cc.pad;
        cc.state=cc.code==BEGIN_WORD && cc.size<=MAX_PACKET?BODY:DRAIN;
        if(!cc.remain)complete_reply();
        return;
    }
    for(unsigned i=0;i<12 && cc.remain;i++) {
        bool word=cc.state==BODY && cc.used+4<=cc.size;
        unsigned take=word?4:1;
        if(n<take)break;
        if(!cc_read(&v,word)){disable_link(1);return;}
        if(cc.used<cc.size && cc.used<MAX_PACKET) {
            if(word)cc.packet[cc.used/4]=v;
            else ((uint8_t*)cc.packet)[cc.used]=(uint8_t)v;
        }
        n-=take;cc.remain-=take;cc.used+=take;++cc.reads;
        if((i&3)==3 && stream_ticks()-now>LIVE_TPS/1600)break;
    }
    if(!cc.remain)complete_reply();
    else if(!n)cc.next=now+ticks_ms(1);
}
void cc_service(bool permit_request) {
    if(cc.state==IDLE) {
        guide_service(permit_request);
        /* A late guide reply must never be read as a caption or a
         * reception status. A/V transfers have a separate data port. */
        if(guide_fault()){disable_link(5);return;}
        if(guide_busy())return;
    }
    if(cc.state==DISABLED || (cc.state==IDLE && (!permit_request || !receiving())))return;
    uint64_t t=stream_ticks();
    step_link(permit_request,t);
    unsigned cost=micros(stream_ticks()-t);
    if(cost>cc.peak)cc.peak=cost;
}
void cc_finish(bool changing) {
    /* A channel command shares the same FIFO. Finish the outstanding
     * caption before retuning, after playback has already stopped. */
    if(changing && cc.state!=DISABLED) {
        for(unsigned i=0;i<1300 && !cc_idle();i++) {
            cc_service(false);
            if(cc_idle() || cc.state==DISABLED || !delay_us(250))break;
        }
        if(!cc_idle() && cc.state!=DISABLED)disable_link(2);
    }
    guide_end();
    log_event("CC_END ch=%u screen=%u switches=%u polls=%u ok=%u negative=%u empty=%u "
              "unexpected=%u state=%u suspended=%u timeout=%u bus=%u last=%04X ack=%02X bytes=%u reads=%u "
              "groups=%u mgmt=%u other_lang=%u text=%u malformed=%u crc_warn=%u unsupported=%u "
              "glyphs=%u drcs=%u shown=%u clear=%u trim=%u dropped=%u duplicate=%u "
              "vheader=%u vstep=%u synced=%u arrival=%u max_us=%u raster_us=%u",
              cc.channel,placement,cc.toggles,cc.queries,cc.ok,cc.neg,cc.empty,cc.unknown,cc.state,
              cc.disabled,cc.stall,cc.busErr,cc.code,cc.ack,cc.bytes,cc.reads,cc.packets,cc.management,
              cc.second,cc.statements,cc.malformed,cc.crcWarn,cc.unsupported,cc.glyphs,cc.drcs,cc.draws,
              cc.clears,cc.trim,cc.drops,cc.duplicate,cc.videoHeaders,cc.clockSteps,cc.aligned,cc.fallback,cc.peak,cc.rasterUs);
}
