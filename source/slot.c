/* Stock DS-TV transfer formats. The OS is asked for NTR card mode by
 * the TWL application header. Never reset the card or change its session. */
#include <nds.h>
#include <calico/nds/scfg.h>
#include <calico/nds/ntrcard.h>
#include <calico/system/tick.h>
#include "player.h"
#include "timing.h"

static bool owned;
uint64_t now_us(void) {
    uint64_t t=tickGetCount();
    return t/TICK_FREQ*1000000ULL + (t%TICK_FREQ)*1000000ULL/TICK_FREQ;
}
bool user_stop(void) {
    scanKeys();
    return pmShouldReset() || (keysHeld()&KEY_LID) || ((keysHeld()&KEY_B) && !game_owns_b() && !reserve_owns_b());
}
bool area_shortcut(void){return (keysHeld()&KEY_A)!=0;}
bool slot_empty(void) {
    return scfgIsPresent() && (REG_SCFG_MC & SCFG_MC_IS_EJECTED);
}
static bool ready(void) {
    return scfgIsPresent() && (REG_SCFG_MC & (SCFG_MC_POWER_MASK|SCFG_MC_IS_EJECTED))==SCFG_MC_POWER_ON;
}
bool slot_open(void) {
    bool scfg=scfgIsPresent();
    log_event("SLOT twl=%d boot=%u scfg=%d mc=%04X request_NTR=1",
              isDSiMode(),(unsigned)g_envBootParam->boot_src,scfg,scfg?(unsigned)REG_SCFG_MC:0u);
    if (!log_ok() || !isDSiMode() || !ready()) return false;
    owned=ntrcardOpen();
    if(!owned) { log_event("OPEN failed"); return false; }
    uint32_t ctrl=REG_NTRCARD_ROMCNT;
    log_event("OPEN ok calico_guess=%u ROMCNT=%08lX", (unsigned)ntrcardGetMode(),(unsigned long)ctrl);
    return log_ok() && !(ctrl&NTRCARD_ROMCNT_BUSY);
}
void slot_close(void) {
    if (owned && !(REG_NTRCARD_ROMCNT & NTRCARD_ROMCNT_BUSY)) ntrcardClose();
    owned=false;
}

static uint32_t swap16(uint32_t word) { return ((word&255)<<8) | ((word>>8)&255); }
static bool allowed_write(unsigned addr, unsigned port) {
    if (port==3) return addr==0x6000e;
    if (port) return false;
    switch(addr) {
        case 0: case 2: case 4: case 0x200: case 0x202: case 0x204:
        case 0x206: case 0x208: case 0x20a: case 0x226: case 0x240:
        case 0x242: case 0x248: case 0x24a: case 0x254: case 0x60002:
        case 0x60006: case 0x6000a: case 0x600f0: case 0x60100: return true;
        default: return false;
    }
}
bool io(uint8_t op,uint8_t port,uint32_t addr,uint16_t param,uint32_t *dst) {
    if (!owned || !log_ok() || !ready()) return false;
    unsigned want=0;
    uint32_t ctrl=0, first=0, last=0;
    if (op==0xb8 || op==0xb7) {
        if (op==0xb7 && (addr<0xae400 || addr>=0x15f600 || (addr&511))) return false;
        first=op | (__builtin_bswap32(addr)<<8);
        last=addr&255;
        ctrl=(op==0xb8)?0xa7416017u:0xa1416017u;
        want=(op==0xb8)?1:128;
    } else {
        first=(unsigned)op|((unsigned)port<<8)|(swap16(addr>>16)<<16);
        last=swap16(addr)|(swap16(param)<<16);
        if (op==0xc1 && param==0xffff) {ctrl=0xa7406000u;want=1;}
        else if(op==0xc3 && !port) {
            unsigned offset=addr & 0xfff;
            bool video=addr>=0x80000 && addr<0x84000 && !(addr&511) && param==512;
            bool audio=addr>=0x40000 && addr<0x42000 && !(addr&511) &&
                ((param==512 && offset<3072) || (param==288 && offset==512) ||
                 (param==128 && offset==3072));
            if(!video && !audio)return false;
            /* Even a partial audio request clocks a full 512-byte slot block. */
            ctrl=0xa1406000u;want=128;
        }
        else if(op==0xc5 && allowed_write(addr,port)) ctrl=0xa0406000u;
        else return false;
    }
    if((!dst && want) || (REG_NTRCARD_ROMCNT & NTRCARD_ROMCNT_BUSY)) return false;
    uint64_t start=tickGetCount();
    REG_NTRCARD_CNT=NTRCARD_CNT_ENABLE|NTRCARD_CNT_TX_IE;
    REG_NTRCARD_ROMCMD_HI=first;
    REG_NTRCARD_ROMCMD_LO=last;
    REG_NTRCARD_ROMCNT=ctrl;
    unsigned words=0, loops=0;
    uint32_t status;
    do {
        status=REG_NTRCARD_ROMCNT;
        if (words<want && (status & NTRCARD_ROMCNT_DATA_READY)) {
            dst[words++]=REG_NTRCARD_FIFO;
        }
        if ((++loops & 255)==0 &&
            (loops>=1048576 || tickGetCount()-start>=ticksFromUsec(150000))) {
            log_event("TIMEOUT op=%02X addr=%08lX rx=%u ROMCNT=%08lX",
                op,(unsigned long)addr,words*4,(unsigned long)status);
            return false;
        }
    } while(status & NTRCARD_ROMCNT_BUSY);
    if (words!=want || !ready()) {
        log_event("TRANSFER_ERROR op=%02X addr=%08lX rx=%u expected=%u",
            op,(unsigned long)addr,words*4,want*4);
        return false;
    }
    return true;
}

