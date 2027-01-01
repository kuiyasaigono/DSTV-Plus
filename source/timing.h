#pragma once
/* Keep the elapsed-time check and the secondary poll limit independent.
 * Calico's tickGetCount() reads timer 2 but does not start it. */
static bool bounded_wait(unsigned usec) {
    if (usec>500000) return false;
    const uint64_t begin=tickGetCount();
    const uint32_t target=ticksFromUsec(usec)+1;
    uint64_t checkpoint=begin;
    const unsigned limit=8192u+usec*16u;
    for (unsigned polls=1;polls<=limit;++polls) {
        uint64_t now=tickGetCount();
        if (now<begin) return false;
        if (now-begin>=target) return true;
        if ((polls&2047u)==0) {
            if (checkpoint==now) return false;
            if (usec>=1000 && user_stop()) return false;
            checkpoint=now;
        }
    }
    return false;
}
bool start_clock(void) {
    tickInit();
    return bounded_wait(100);
}
bool delay_us(unsigned usec) {
    return bounded_wait(usec);
}
