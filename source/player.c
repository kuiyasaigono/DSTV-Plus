#include <string.h>
#include <stdio.h>
#include "player.h"
#include "schedule.h"

enum { FRAME_PERIOD=(LIVE_TPS+7)/15, MAX_EARLY=2, MAX_PROBES=4 };
_Static_assert(PCM_PREFILL+MAX_EARLY+3<PCM_SLOTS,"allow early PCM pulls");
_Static_assert(PCM_SLOTS>=2*PCM_PREFILL+2,"separate reader, writer and silence");
static uint32_t ring[2][PCM_SLOTS][PCM_WORDS] __attribute__((aligned(32)));
static unsigned volume=3;
static bool outdoorSpeaker;
void speaker_profile(bool outdoor){outdoorSpeaker=outdoor;}
static int16_t boost(int a){
 int t=a<0?-a:a;
 t=t<8192?t*3/2:12288+(t-8192)*5/6;
 return (int16_t)(a<0?-t:t);
}
static void speaker_level(uint32_t *words){
 for(unsigned i=0;i<PCM_WORDS;i++){
  uint32_t v=words[i];
  words[i]=(uint16_t)boost((int16_t)v)|((uint32_t)(uint16_t)boost((int16_t)(v>>16))<<16);
 }
}
static bool mute, sequential;
void player_reset(void) {
    cc_reset();
    avsync_init();
    rec_init();
    mute=sequential=false;
    volume=3;
}
typedef struct {
    uint64_t start, due, nextKey, lastTick;
    unsigned polls, held, action, queued, writeAt, running, retries, disabled;
    unsigned frames, blockCount, active, detail, changes, firstVid, firstAud;
    unsigned prevVideo, repeats, prevAudio;
    unsigned maxLate, maxRead, restarts, overFlags, signals, peak;
    uint32_t flags, vflags;
    unsigned maxStat, skip, gainChanges, toggles, seqFrames, forced, slow, different;
    uint64_t prevAudioTime, prevFrameTime, markedAt;
    unsigned marks, catchups, flagRun, maxFlag, zeros, maxZero;
    unsigned same, maxSame, maxA, maxV, aAt, vAt, delayedA, delayedV;
    unsigned localA, localV, noPic, maxNoPic;
    uint64_t look, handoff,lastSound,lastChange;
    unsigned retriesRx;
    bool rxConfirmed,limitLogged;
    unsigned channel, probes, early, reserve, probeAt, clear, restored, released;
    unsigned one, empty, activeBoth, firstUs, maxAdvance;
    uint32_t first, pattern;
    unsigned edgeMax, jumps, blends, lastStyle;
    int prevL,prevR;
    bool edgeValid,markPending;
    uint64_t syncUntil,keyStamp;
    unsigned syncPanel,syncRev;
    const char *error;
    bool lastLit, lastData, stuck;
} Stream;
static Stream s;

static unsigned msec(uint64_t ticks) { return (unsigned)(ticks*1000/LIVE_TPS); }
static unsigned usec(uint64_t ticks) { return (unsigned)(ticks*1000000/LIVE_TPS); }
/* Same clock as PLAY_BEGIN. Log only counters, never caption or programme
 * text. log_event is the receiver's deferred RAM log while playing. */
static struct {
 unsigned id,begin,speed,frames,detail,changed,shown,audio,active,lateA,lateV,skip,restarts;
 unsigned zero,blank,same,maxZero,maxBlank,maxSame,maxA,maxV,atA,atV,cc,hits,topics,native,context,matched,genre,minor;
} tool;
static void activity(unsigned id,uint64_t now){
 unsigned speed=id>=2?remote_speed():0;
 if(tool.id==id && speed==tool.speed)return;
 static const char *const names[]={"OFF","TVYAN","FIRE","FLAGMAN","LION","JUDGE","OCTOPUS","PARACHUTE","PAUSE"};
 unsigned ms=now>=s.start?msec(now-s.start):0,shown,maxV,forced;
 screen_stats(&shown,&maxV,&forced);
 if(tool.id){
  log_event("TOOL_END ch=%u tool=%s speed=%u start_ms=%u end_ms=%u frames=%u picture=%u changed=%u shown=%u audio=%u nonzero=%u a_gap_us=%u a_at_ms=%u v_gap_us=%u v_at_ms=%u a_lag=%u v_lag=%u resync=%u skip=%u zero_run=%u same_run=%u blank_run=%u cc_shown=%u word_hits=%u genre_lines=%u caption_topics=%u native_lines=%u match_pages=%u guide_start=%u sub_start=%u",
   s.channel,names[tool.id],tool.speed,tool.begin,ms,s.frames-tool.frames,s.detail-tool.detail,s.changes-tool.changed,
   shown-tool.shown,s.blockCount-tool.audio,s.active-tool.active,usec(tool.maxA),tool.atA,usec(tool.maxV),tool.atV,
   s.delayedA-tool.lateA,s.delayedV-tool.lateV,s.restarts-tool.restarts,s.skip-tool.skip,
   tool.maxZero,tool.maxSame,tool.maxBlank,cc_pages()-tool.cc,yan_reactions(false)-tool.hits,yan_reactions(true)-tool.topics,
   yan_context()-tool.context,yan_native()-tool.native,yan_matched()-tool.matched,tool.genre,tool.minor);
 }
 memset(&tool,0,sizeof(tool));
 if(!id || id>=sizeof(names)/sizeof(*names))return;
 tool.id=id;tool.speed=speed;tool.begin=ms;tool.frames=s.frames;tool.detail=s.detail;tool.changed=s.changes;tool.shown=shown;
 tool.audio=s.blockCount;tool.active=s.active;tool.lateA=s.delayedA;tool.lateV=s.delayedV;tool.restarts=s.restarts;
 tool.skip=s.skip;tool.cc=cc_pages();tool.hits=yan_reactions(false);tool.topics=yan_reactions(true);
 tool.native=yan_native();tool.context=yan_context();tool.matched=yan_matched();
 const Programme *p=station(s.channel)->programme;
 tool.genre=p->valid?p->genre:12;tool.minor=p->valid && p->subPlusOne?p->subPlusOne-1:16;
 log_event("TOOL_BEGIN ch=%u tool=%s speed=%u ms=%u video_ready=%u audio_ready=%u",s.channel,names[id],speed,ms,s.detail!=0,s.active!=0);
}
static void sample_activity(unsigned span,bool video,uint64_t now){
 if(video){
  if(span>tool.maxV){tool.maxV=span;tool.atV=msec(now-s.start);}
  tool.blank=s.lastLit?0:tool.blank+1;
  tool.same=s.lastLit && s.same?tool.same+1:0;
  if(tool.same>tool.maxSame)tool.maxSame=tool.same;
  if(tool.blank>tool.maxBlank)tool.maxBlank=tool.blank;
 }else{
  if(span>tool.maxA){tool.maxA=span;tool.atA=msec(now-s.start);}
  tool.zero=s.lastData?0:tool.zero+1;
  if(tool.zero>tool.maxZero)tool.maxZero=tool.zero;
 }
}
static unsigned gain(void) { return mute ? 0 : volume*192; }
static void silence_ring(void) {
    memset(ring,0,sizeof(ring));
    pcm_commit(ring,sizeof(ring));
    s.writeAt=s.queued=s.running=s.reserve=0;
    s.look=0;
    s.released=s.clear=0;
    s.edgeValid=false;
}
static void recover(void) {
    if(s.running)pcm_stop();
    silence_ring();
    ++s.restarts;
    s.due=stream_ticks();
}
static void interval(uint64_t t,bool video,bool seq) {
    uint64_t *prev=video?&s.prevFrameTime:&s.prevAudioTime;
    if(*prev && t>=*prev) {
        uint64_t diff=t-*prev;
        unsigned span=diff>UINT32_MAX?UINT32_MAX:(unsigned)diff;
        if(tool.id)sample_activity(span,video,t);
        if(video) {
            if(span>s.localV)s.localV=span;
            if(span>s.maxV){s.maxV=span;s.vAt=msec(t-s.start);}
            if(span>(seq?LIVE_TPS*135/1000:LIVE_TPS*90/1000))++s.delayedV;
        } else {
            if(span>s.localA)s.localA=span;
            if(span>s.maxA){s.maxA=span;s.aAt=msec(t-s.start);}
            if(span>AUDIO_PERIOD*3/2)++s.delayedA;
        }
    }
    *prev=t;
}
/* A long 11 streak was associated with broken audio on retune. Look
 * for the next readable page between regular pulls. Do not skip a
 * page, stop the speakers, or poll synchronously in the video path.
 * An early pull moves the writer ahead by at most one slot. */
static bool ready_page(uint32_t f) {
    unsigned side=1u<<((f>>3)&1u);
    return (f&4u) && (f&side) && ((f^s.flags)&8u);
}
static void take_early(uint64_t now,uint32_t f) {
    if(now>=s.due || s.early>=MAX_EARLY)return;
    unsigned shift=usec(s.due-now);
    if(shift>s.maxAdvance)s.maxAdvance=shift;
    ++s.early;
    ++s.reserve;
    s.due=now;
    s.look=0;
    s.clear=0;
    s.released=s.blockCount;
    log_event("EARLY ch=%u block=%u ms=%u flags=%08lX advance_us=%u reserve=%u",
              s.channel,s.blockCount,msec(now-s.start),(unsigned long)f,shift,s.reserve);
}
static bool check_phase(void) {
    if(s.flagRun<9 || !s.lastData || !s.running || s.look ||
       s.blockCount<s.probeAt || s.early>=MAX_EARLY || s.probes>=MAX_PROBES)return true;
    uint64_t t=stream_ticks();
    if(t>=s.due || s.due-t<LIVE_TPS/100)return true;
    uint32_t after,ref;
    if(!stream_pending(&after,&ref)){s.error="PHASE";return false;}
    ++s.probes;
    s.probeAt=s.blockCount+(15u<<(s.probes-1));
    log_event("PHASE_FIX ch=%u ms=%u block=%u run=%u try=%u before=%08lX post=%08lX ref=%08lX",
              s.channel,msec(t-s.start),s.blockCount,s.flagRun,s.probes,
              (unsigned long)s.flags,(unsigned long)after,(unsigned long)ref);
    if(ready_page(after))take_early(stream_ticks(),after);
    else s.look=t+LIVE_TPS/1000;
    return log_ok();
}
static bool pending_page(uint64_t now) {
    if(!s.look)return true;
    if(now>=s.due || s.due-now<LIVE_TPS/500) {
        s.look=0;
    } else if(now>=s.look) {
        uint32_t f;
        if(!stream_flags(&f)){s.error="PHASE";return false;}
        if(ready_page(f))take_early(now,f);
        else s.look=now+LIVE_TPS/1000;
    }
    return true;
}

/* Compare only neighbouring signed PCM16 samples. Smooth a hard jump
 * in the problem state over the first 32 samples, without changing
 * the block size or applying a filter to the rest of the program. */
static unsigned distance(int x,int y) {
    return (unsigned)(x>y?x-y:y-x);
}
static void ramp_start(uint32_t *p,int prev) {
    for(int i=0;i<16;++i) {
        uint32_t v=p[i];
        int a=(int16_t)v,b=(int16_t)(v>>16);
        a=prev+((a-prev)*(2*i+1))/32;
        b=prev+((b-prev)*(2*i+2))/32;
        p[i]=(uint16_t)a|((uint32_t)(uint16_t)b<<16);
    }
}
static void join_pcm(uint32_t *l,uint32_t *r) {
    unsigned near=0;
    for(unsigned i=0;i<8;i++) {
        near+=distance((int16_t)l[i],(int16_t)(l[i]>>16));
        near+=distance((int16_t)r[i],(int16_t)(r[i]>>16));
    }
    if(s.edgeValid) {
        unsigned a=distance(s.prevL,(int16_t)l[0]),b=distance(s.prevR,(int16_t)r[0]);
        unsigned edge=a>b?a:b;
        if(edge>s.edgeMax)s.edgeMax=edge;
        if(edge>2048 && edge>8*(near+s.lastStyle)/32+512) {
            ++s.jumps;
            if(s.flagRun>=2 || s.released==s.blockCount-1) {
                ramp_start(l,s.prevL);
                ramp_start(r,s.prevR);
                ++s.blends;
            }
        }
    }
    s.lastStyle=0;
    for(unsigned i=PCM_WORDS-8;i<PCM_WORDS;i++) {
        s.lastStyle+=distance((int16_t)l[i],(int16_t)(l[i]>>16));
        s.lastStyle+=distance((int16_t)r[i],(int16_t)(r[i]>>16));
    }
    s.prevL=(int16_t)(l[PCM_WORDS-1]>>16);
    s.prevR=(int16_t)(r[PCM_WORDS-1]>>16);
    s.edgeValid=true;
}
static bool read_pcm(uint64_t now) {
    /* Leave one whole PCM block before the reader even when late.
     * Normal scheduling stays tied to the original sound-start tick. */
    uint64_t late=now-s.due;
    if(late>s.maxLate)s.maxLate=late>UINT32_MAX?UINT32_MAX:(unsigned)late;
    if(late>=(PCM_PREFILL-2)*AUDIO_PERIOD)recover();
    else if(late>=AUDIO_PERIOD)++s.catchups;
    unsigned slot=s.writeAt;
    uint32_t *left=ring[0][slot], *right=ring[1][slot];
    uint32_t flags=0;
    if(!s.blockCount)s.firstUs=usec(stream_ticks()-s.handoff);
    if(!stream_audio(left,right,&flags) || flags==UINT32_MAX) {
        s.error="AUDIO";
        return false;
    }
    if(!s.blockCount)s.first=flags;
    if(s.blockCount<16)s.pattern=(s.pattern<<2)|(flags&3u);
    s.flags=flags;
    ++s.blockCount;
    if((flags&3)==1 || (flags&3)==2) {
        ++s.one;
        if(s.released && ++s.clear==8) {
            ++s.restored;
            log_event("SINGLE_RUN ch=%u start_block=%u block=%u ms=%u",
                      s.channel,s.released,s.blockCount,msec(now-s.start));
            s.released=0;
        }
    } else {
        s.clear=0;
        if(!(flags&3))++s.empty;
    }
    if((flags&3)==3) {
        ++s.overFlags;
        if(++s.flagRun>s.maxFlag)s.maxFlag=s.flagRun;
    } else s.flagRun=0;

    /* Keep the original PCM16 byte order. Sample the two planes for
     * diagnostics without scanning or logging the entire audio buffer. */
    uint32_t sig=0x12923711u, bits=0, diff=0;
    unsigned peak=0;
    for(unsigned n=0;n<PCM_WORDS;n+=8) {
        uint32_t l=left[n],r=right[n];
        bits|=l|r;diff|=l^r;
        sig=(sig^(l+17u*r))*16777619u;
        int x=(int16_t)l, y=(int16_t)(r>>16);
        unsigned a=(unsigned)(x<0?-x:x), b=(unsigned)(y<0?-y:y);
        if(a>peak)peak=a;
        if(b>peak)peak=b;
    }
    if(diff)++s.different;
    if(peak>s.peak)s.peak=peak;
    s.lastData=bits!=0;
    if(bits) {
        if(!s.active)s.firstAud=msec(stream_ticks()-s.start);
        if(s.active && sig==s.prevAudio)++s.repeats;
        ++s.active;
        s.lastSound=s.lastTick;
        s.zeros=0;
        s.prevAudio=sig;
    }
    if(!bits && s.active && ++s.zeros>s.maxZero)s.maxZero=s.zeros;
    if(bits && (flags&3)==3)++s.activeBoth;
    join_pcm(left,right);
    avsync_audio(left,right);
    if(outdoorSpeaker){speaker_level(left);speaker_level(right);}
    pcm_commit(left,PCM_WORDS*4);
    pcm_commit(right,PCM_WORDS*4);
    interval(stream_ticks(),false,false);
    if(s.running) {
        /* Erase retired slots so a long stall encounters silence before
         * the hardware can loop back to old sound. */
        unsigned old=(slot+PCM_SLOTS-PCM_PREFILL-2-s.reserve)%PCM_SLOTS;
        for(unsigned i=0;i<2;i++) {
            memset(ring[i][old],0,PCM_WORDS*4);
            pcm_commit(ring[i][old],PCM_WORDS*4);
        }
    }
    s.writeAt=(slot+1)%PCM_SLOTS;
    s.due+=AUDIO_PERIOD;
    if(!s.running && !s.disabled && ++s.queued==PCM_PREFILL) {
        uint64_t start=stream_ticks();
        s.running=pcm_start(ring[0][0],ring[1][0],gain());
        /* Preserve the phase of the input clock across speaker startup.
         * Do not let a late fifth read postpone all subsequent reads. */
        if(start>=s.due)s.due=start+AUDIO_PERIOD;
        if(s.running!=PCM_MASK) {
            pcm_stop();
            s.running=0;
            ++s.retries;
            if(s.retries>=2)s.disabled=1;
            recover();
        }
    }
    return check_phase();
}

bool stream_service(void) {
    uint64_t now=stream_ticks();
    if(now<s.lastTick || (now==s.lastTick && ++s.polls>2048)) {
        s.stuck=true;
        return false;
    }
    if(now!=s.lastTick)s.polls=0;
    s.lastTick=now;
    if(now>=s.nextKey) {
        unsigned k=stream_buttons();
        activity(remote_activity(),now);
        unsigned down=k&~s.held;
        s.held=k;
        s.nextKey=now+LIVE_TPS/200;
        if(k&KEYSTOP)s.action=KEYSTOP;
        if(s.action==KEYSTOP)return false;
        if(down&(KEYDEFAULT|KEYDELAY|KEYAHEAD)){
            s.markPending=false;
            bool locked=rec_busy();
            avsync_adjust((down&KEYDEFAULT)?0:(down&KEYAHEAD)?-1:1,locked);
            s.syncPanel=!avsync_available()?3:locked?2:1;
            s.syncUntil=now+LIVE_TPS*2;++s.syncRev;
        }
        if(down&KEYMARK){s.markPending=true;s.keyStamp=now;}
        if((k&KEYMARK) && (down&(KEYDOWNCH|KEYUPCH|KEYLOUD))) {
            s.markPending=false;
            bool locked=rec_busy();
            int op=(down&KEYLOUD)?0:(down&KEYDOWNCH)?-1:1;
            avsync_adjust(op,locked);
            s.syncPanel=!avsync_available()?3:locked?2:1;
            s.syncUntil=now+LIVE_TPS*2;
            ++s.syncRev;
            down&=~(KEYDOWNCH|KEYUPCH|KEYLOUD);
        }
        if(!(k&KEYMARK) && s.markPending) {
            if(!s.marks || s.keyStamp-s.markedAt>=LIVE_TPS/3) {
                s.markedAt=s.keyStamp;
                ++s.marks;
            }
            s.markPending=false;
        }
        if(!s.action)s.action=down&(KEYDOWNCH|KEYUPCH|KEYRETRY|KEYDIAL);
        if(!s.action && (down&KEYREC))rec_toggle((k&KEYREC_PAD)!=0);
        if(down&KEYCAPTION)cc_change();
        if(down&KEYMODE) {
            sequential=!sequential;
            s.slow=0;
            ++s.toggles;
        }
        if(down&(KEYLOUD|KEYSOFT|KEYMUTE)) {
            if(down&KEYMUTE)mute=!mute;
            if(down&KEYLOUD){if(volume<8)++volume;mute=false;}
            if((down&KEYSOFT) && volume>0)--volume;
            if(s.running)pcm_gain(gain());
            ++s.gainChanges;
        }
    }
    if(!pending_page(now))return false;
    /* Drain overdue data before another card batch. Keep this loop
     * bounded even if the receiver unexpectedly becomes very slow. */
    for(unsigned i=0;i<3 && now>=s.due;i++) {
        if(!read_pcm(now))return false;
        now=stream_ticks();
    }
    return true;
}

static void picture_stats(const uint32_t *p) {
    /* Ignore the leading sectors. Check sparse interior pixels only,
     * without a full-frame CRC or any test gating the actual display. */
    unsigned lit=0,edges=0;
    uint32_t h=2166136261u,old=0;
    for(unsigned row=25;row<167;row+=3) {
        for(unsigned x=2;x<126;x+=5) {
            uint32_t pair=p[row*128+x]&0x7fff7fffu;
            if(pair)++lit;
            if(x>2 && pair!=old)++edges;
            h=(h^pair)*16777619u;
            old=pair;
        }
    }
    s.lastLit=lit>=12 && edges>=8;
    if(s.lastLit) {
        if(!s.detail)s.firstVid=msec(stream_ticks()-s.start);
        if(!s.detail || h!=s.prevVideo)s.lastChange=s.lastTick;
        if(s.detail && h!=s.prevVideo)++s.changes;
        if(s.detail && h==s.prevVideo) {
            if(++s.same>s.maxSame)s.maxSame=s.same;
        } else s.same=0;
        s.noPic=0;
        ++s.detail;
        s.prevVideo=h;
    }
    if(!s.lastLit && s.detail && ++s.noPic>s.maxNoPic)s.maxNoPic=s.noPic;
    ++s.frames;
}
static void report_stats(const Report *r,unsigned elapsed,unsigned fps10) {
    unsigned shown,blanks,fallback;
    screen_stats(&shown,&blanks,&fallback);
    log_event("LIVE ch=%u ms=%u state32=%u frames=%u fps10=%u picture=%u changed=%u first_v_ms=%u "
              "audio=%u nonzero=%u first_a_ms=%u repeated=%u peak=%u mask=%02X retry=%u "
              "gain=%u mute=%u resync=%u late_us=%u read_us=%u log_cpu_us=%u af=%08lX vf=%08lX low3=%u skip=%u mode=%s seq_frames=%u toggles=%u auto_std=%u lr_diff=%u "
              "a_gap_us=%u v_gap_us=%u catchup=%u a_lag=%u v_lag=%u shown=%u max_vbl=%u forced_flip=%u "
              "low3_run=%u zero_run=%u same_run=%u blank_run=%u marks=%u "
              "single=%u active_low3=%u run_now=%u early=%u single_ok=%u jumps=%u blend=%u cc=%u cc_shown=%u cc_err=%u",
              r->channel,elapsed,s.signals,s.frames,fps10,s.detail,s.changes,s.firstVid,
              s.blockCount,s.active,s.firstAud,s.repeats,s.peak,s.running,s.retries,
              volume,(unsigned)mute,s.restarts,usec(s.maxLate),usec(s.maxRead),usec(s.maxStat),
              (unsigned long)s.flags,(unsigned long)s.vflags,s.overFlags,s.skip,sequential?"SEQ":"STD",s.seqFrames,s.toggles,s.forced,s.different,
              usec(s.localA),usec(s.localV),s.catchups,s.delayedA,s.delayedV,shown,blanks,fallback,
              s.maxFlag,s.maxZero,s.maxSame,s.maxNoPic,s.marks,
              s.one,s.activeBoth,s.flagRun,s.early,s.restored,s.jumps,s.blends,
              cc_position(),cc_pages(),cc_errors());
    s.localA=s.localV=0;
}

/* Poll alongside the existing status read, never in the PCM critical
 * section. Raw samples are upstream of volume/mute. Treat a moving PTS
 * as progress even on black, still or silent programme material. */
static bool need_reselect(uint64_t t){
    uint64_t pts=cc_last_clock();
    uint64_t quiet=t>=s.lastSound?t-s.lastSound:0;
    uint64_t still=t>=s.lastChange?t-s.lastChange:0;
    if(s.retriesRx && quiet<2u*LIVE_TPS && still<2u*LIVE_TPS && s.active && s.changes){
        if(!s.rxConfirmed){
            s.rxConfirmed=true;
            log_event("RX_RESUMED ch=%u attempt=%u ms=%u changed=%u audio=%u",
                      s.channel,s.retriesRx,msec(t-s.start),s.changes,s.active);
        }
        if(t-s.start>=30u*LIVE_TPS){s.retriesRx=0;s.limitLogged=false;}
    }
    unsigned seconds=s.retriesRx?12:8;
    if(!s.active || !s.detail || (!pts && s.signals==10))seconds=16;
    uint64_t wait=seconds*LIVE_TPS;
    if(quiet<wait || still<wait || (pts && (t<pts || t-pts<wait)))return false;
    if(s.retriesRx>=2){
        if(!s.limitLogged)log_event("RX_LIMIT ch=%u attempts=%u",s.channel,s.retriesRx);
        s.limitLogged=true;return false;
    }
    if(s.action || s.look || !cc_idle() || guide_fault() || timer_pending())return false;
    log_event("RX_STALL ch=%u attempt=%u ms=%u quiet_ms=%u still_ms=%u pts_ms=%u state32=%u rec=%u timer=%u",
              s.channel,s.retriesRx+1,msec(t-s.start),msec(quiet),msec(still),
              pts?msec(t-pts):0,s.signals,rec_capturing(),timer_active());
    return true;
}

static enum PlayerExit playback_loop(Report *r,unsigned *next) {
    uint64_t next_frame=s.start, display=s.start, checkpoint=s.start+LIVE_TPS;
    uint64_t rateStart=s.start, refresh=s.start+LIVE_TPS*2u;
    unsigned panelRev=0,recRev=0,syncRev=0,remoteRev=0;
    bool lastMode=sequential;
    uint64_t lastRead=s.start;
    unsigned recent=0,fps10=0,prevGain=0,prevToggle=0,prevMode=0,prevMark=0;
    for(;;) {
        if(!stream_service())break;
        if(s.action) {
            *next=r->channel;
            if(s.action&KEYDOWNCH)*next=r->channel==13?62:r->channel-1;
            else if(s.action&KEYUPCH)*next=r->channel==62?13:r->channel+1;
            else if(s.action&KEYDIAL)*next=remote_target();
            return PLAY_CHANGE;
        }
        uint64_t t=stream_ticks();
        /* Start a contiguous read just after an audio refill. Up to three
         * PCM blocks then fit in the interval between pictures. */
        bool seq=sequential;
        if(lastMode && !seq && next_frame>lastRead+FRAME_PERIOD)next_frame=lastRead+FRAME_PERIOD;
        lastMode=seq;
        bool in_window=!seq || (s.due>t && s.due-t>AUDIO_PERIOD-LIVE_TPS/80);
        if(s.due>t && s.due-t>LIVE_TPS/125)cc_present();
        if(t>=next_frame && in_window) {
            lastRead=t;
            uint32_t *p=NULL;
            if(!stream_video(&p,&s.vflags,seq) || s.vflags==UINT32_MAX) {
                if(!s.error)s.error="VIDEO";
                break;
            }
            uint64_t read=stream_ticks()-t;
            if(read>s.maxRead)s.maxRead=(unsigned)read;
            if(!stream_service())break;
            picture_stats(p);
            stream_picture(p);
            if(avsync_primed())rec_video(p);
            interval(stream_ticks(),true,seq);
            if(seq) {
                ++s.seqFrames;
                /* Let a slow cartridge return to audio-first service. */
                s.slow=read>=LIVE_TPS*96/1000?s.slow+1:0;
                if(s.slow>=2 && sequential) {
                    sequential=false;
                    ++s.forced;
                    checkpoint=0;
                    display=0;
                }
                next_frame=t+3*AUDIO_PERIOD-LIVE_TPS/100;
            } else next_frame+=FRAME_PERIOD;
            uint64_t after=stream_ticks();
            if(after>=next_frame+FRAME_PERIOD) {
                next_frame=after;
                ++s.skip;
            }
            if(!stream_service())break;
        }
        t=stream_ticks();
        if(t>=refresh && cc_idle()) {
            if(!stream_reception(&s.signals)){s.error="STATUS";break;}
            refresh=t+2u*LIVE_TPS;
            if(!stream_service())break;
            if(need_reselect(t))return PLAY_RESCUE;
        }
        /* Subtitle I/O has its own bounded work slice. No card
         * commands between video sectors or within a stereo pair. */
        t=stream_ticks();
        if(!s.action && !s.look && s.due>t && s.due-t>LIVE_TPS/225 &&
           (s.running || s.disabled) && t-s.start>LIVE_TPS/4) {
            cc_service(t<refresh && s.signals==10);
            t=stream_ticks();
            if(t>=s.due && !stream_service())break;
        }
        if(t-rateStart>=LIVE_TPS) {
            fps10=(unsigned)((uint64_t)(s.frames-recent)*10u*LIVE_TPS/(t-rateStart));
            rateStart=t;recent=s.frames;
        }
        if(s.marks!=prevMark) {
            prevMark=s.marks;
            log_event("MARK ch=%u ms=%u mark=%u frame=%u audio=%u state32=%u mode=%s",
                      r->channel,msec(s.markedAt-s.start),s.marks,s.frames,s.blockCount,
                      s.signals,sequential?"SEQ":"STD");
            display=checkpoint=0;
        }
        /* On real hardware updating this panel can cost 16 ms. Draw
         * just after a refill and never during an audio phase probe. */
        bool draw=t>=display || s.gainChanges!=prevGain || s.toggles!=prevMode;
        rec_poll();
        if(timer_active() && !rec_busy())timer_result(r->channel);
        if(!s.action && !s.look && s.due>t && s.due-t>LIVE_TPS/180){
            int action=timer_service(r->channel,s.signals==10 && avsync_primed(),t);
            if(action<0)return PLAY_STOP;
            if(action>0){*next=(unsigned)action;return PLAY_CHANGE;}
        }
        if(syncRev!=s.syncRev || remoteRev!=remote_change())draw=true;
        if(panelRev!=cc_revision() || recRev!=rec_revision())draw=true;
        t=stream_ticks();
        if(draw && !s.look && s.due>t && s.due-t>LIVE_TPS/50) {
            panelRev=cc_revision();remoteRev=remote_change();
            recRev=rec_revision();
            syncRev=s.syncRev;
            prevMode=s.toggles;
            prevGain=s.gainChanges;
            display=t+LIVE_TPS/2;
            LiveView v={r->channel,(unsigned)((t-s.start)/LIVE_TPS),fps10,volume,r->number,
                        s.signals,s.restarts,mute,s.lastLit,s.lastData,s.running==PCM_MASK,sequential,
                        s.marks && t>=s.markedAt && t-s.markedAt<2*LIVE_TPS,
                        t<s.syncUntil?s.syncPanel:0};
            stream_show(&v);
            if(!stream_service())break;
        }
        if(s.toggles!=prevToggle) {
            prevToggle=s.toggles;
            checkpoint=0;
        }
        if(t>=checkpoint) {
            if(s.running && pcm_check()!=PCM_MASK) {
                ++s.retries;
                if(s.retries>=2)s.disabled=1;
                recover();
            }
            uint64_t a=stream_ticks();
            report_stats(r,msec(a-s.start),fps10);
            if(!log_ok())break;
            unsigned cost=(unsigned)(stream_ticks()-a);
            if(cost>s.maxStat)s.maxStat=cost;
            checkpoint=s.start+((t-s.start)/(5u*LIVE_TPS)+1)*(5u*LIVE_TPS);
            if(!stream_service())break;
        }
        t=stream_ticks();
        if((t<next_frame || !in_window) && t<s.due && !rec_pause()) {
            if(stream_buttons()&KEYSTOP)s.action=KEYSTOP;
            else s.stuck=true;
            break;
        }
    }
    if(s.action==KEYSTOP || stream_interrupted())return PLAY_STOP;
    return s.stuck?PLAY_TIMING:PLAY_ERROR;
}

enum PlayerExit play_channel(Report *r,unsigned *next,bool switched) {
    unsigned attempt=0;
restart_channel:
    r->stage="PLAY";
    r->rounds=r->audios=r->videos=0;
    r->previewCh=0;
    memset(&s,0,sizeof(s));
    s.channel=r->channel;
    remote_begin(r->channel);
    cc_begin(r->channel);
    avsync_begin(r->channel);
    s.retriesRx=attempt;
    if(!attempt)rec_channel(r->channel);
    pcm_boot();
    silence_ring();
    if(!stream_align(switched,&s.handoff)) {
        r->stage="AUDIO LOCK";
        if(attempt){
            log_event("RX_FAILED ch=%u attempt=%u reason=ALIGN",r->channel,attempt);
            rec_finish("RX_ERROR");timer_result(r->channel);avsync_end();
        }
        return PLAY_ERROR;
    }
    log_event("PLAY_BEGIN ch=%u stereo=PCM16 timer=%u samples=%u blocks=%u prefill=%u ticks=%u "
              "storage=RAM std_target=15 seq_target=10 gain=%u mute=%u mode=%s",r->channel,PCM_TIMER,PCM_SAMPLES,PCM_SLOTS,
              PCM_PREFILL,AUDIO_PERIOD,volume,(unsigned)mute,sequential?"SEQ":"STD");
    if(!log_ok()){
        if(attempt){rec_finish("RX_ERROR");timer_result(r->channel);avsync_end();}
        return PLAY_ERROR;
    }
    s.held=stream_buttons();
    s.signals=10;
    s.lastSound=s.lastChange=s.lastTick=s.start=s.due=stream_ticks();
    activity(remote_activity(),s.start);
    enum PlayerExit reason=playback_loop(r,next);
    if(s.running)pcm_stop();
    ui_se(SE_YAN_END);
    uint64_t elapsed=stream_ticks()-s.start;
    activity(0,s.start+elapsed);
    /* Settle the control port before an SD backlog can consume the
     * remaining reply timeout. Do not retune over an outstanding reply. */
    cc_finish(reason==PLAY_CHANGE || reason==PLAY_RESCUE);
    if(reason==PLAY_RESCUE){
        report_stats(r,msec(elapsed),elapsed?(unsigned)((uint64_t)s.frames*10*LIVE_TPS/elapsed):0);
        rec_discontinuity();
        /* Pause production, keep the single disk writer open and retain
         * the original timer deadline. The next capture needs fresh PCM. */
        uint64_t began=stream_ticks();
        attempt=s.retriesRx;
        enum Phase result;
        r->recovering=true;
        remote_begin(r->channel);
        do{
            ++attempt;
            log_event("RX_RETRY ch=%u attempt=%u rec=%u",r->channel,attempt,rec_capturing());
            result=stream_reselect(r->channel);
            log_event("RX_TUNE ch=%u attempt=%u result=%u locked=%u elapsed_ms=%u",
                      r->channel,attempt,(unsigned)result,result==DONE,msec(stream_ticks()-began));
        }while(result==NO_LOCK && attempt<2 && !stream_interrupted());
        r->recovering=false;
        if(result==DONE && !stream_interrupted()){
            avsync_end();switched=true;
            goto restart_channel;
        }
        log_event("RX_FAILED ch=%u attempt=%u reason=%s",r->channel,attempt,
                  stream_interrupted()?"CANCEL":result==NO_LOCK?"NO_LOCK":"IO");
        s.error="RX";
        reason=stream_interrupted()?PLAY_STOP:result==NO_LOCK?PLAY_NO_LOCK:PLAY_ERROR;
    }
    if(reason==PLAY_CHANGE && (guide_busy() || guide_fault())){s.error="GUIDE";reason=PLAY_ERROR;}
    rec_finish(reason==PLAY_CHANGE?"RETUNE":reason==PLAY_STOP?"STOP":reason==PLAY_NO_LOCK?"NO_LOCK":"ERROR");
    timer_result(r->channel);
    avsync_end();
    unsigned avg10=elapsed?(unsigned)((uint64_t)s.frames*10u*LIVE_TPS/elapsed):0;
    report_stats(r,msec(elapsed),avg10);
    r->rounds=s.frames;
    r->videos=s.changes;
    r->audios=s.active;
    r->seconds=(unsigned)(elapsed/LIVE_TPS);
    r->fps10=avg10;
    r->picture=s.detail;
    r->resync=s.restarts;
    r->speakers=s.running==PCM_MASK;
    log_event("AUDIO_STATS ch=%u first=%08lX first_us=%u pattern16=%08lX single=%u none=%u "
              "low3=%u active_low3=%u max_run=%u last_run=%u probes=%u early=%u single_ok=%u "
              "advance_us=%u jump_peak=%u jumps=%u blend=%u",
              s.channel,(unsigned long)s.first,s.firstUs,(unsigned long)s.pattern,s.one,s.empty,
              s.overFlags,s.activeBoth,s.maxFlag,s.flagRun,s.probes,s.early,s.restored,
              s.maxAdvance,s.edgeMax,s.jumps,s.blends);
    log_event("TIMING ch=%u v_max_us=%u v_at_ms=%u a_max_us=%u a_at_ms=%u "
              "v_lag=%u a_lag=%u restart=%u catchup=%u marks=%u",
              r->channel,usec(s.maxV),s.vAt,usec(s.maxA),s.aAt,s.delayedV,s.delayedA,s.restarts,s.catchups,s.marks);
    log_event("PLAY_END reason=%s ch=%u ms=%u frames=%u picture=%u audio_blocks=%u "
              "active=%u av_seen=%u out=%u resync=%u gain_changes=%u next=%u error=%s",
              reason==PLAY_STOP?"STOP":reason==PLAY_CHANGE?"RETUNE":reason==PLAY_TIMING?"CLOCK":reason==PLAY_NO_LOCK?"NO_LOCK":"IO",
              r->channel,msec(elapsed),s.frames,s.detail,s.blockCount,s.active,
              (unsigned)(s.detail>0 && s.active>0),r->speakers,s.restarts,s.gainChanges,*next,
              reason==PLAY_TIMING?"CLOCK":reason==PLAY_NO_LOCK?"NO_LOCK":reason!=PLAY_ERROR?"NONE":s.error?s.error:"IO");
    return reason;
}
