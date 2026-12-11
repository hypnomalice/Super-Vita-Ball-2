#ifndef SMBITA_VITA_ATTRACT_POLICY_H
#define SMBITA_VITA_ATTRACT_POLICY_H

/* Temporary containment for the confirmed attract-demo GPU hard crash.
 * This does not claim to repair the underlying renderer/driver lockup. */
#ifndef SMBITA_ENABLE_ATTRACT_PLAYBACK
#define SMBITA_ENABLE_ATTRACT_PLAYBACK 0
#endif
#ifndef SMBITA_DIRECT_PRESS_START
#define SMBITA_DIRECT_PRESS_START 1
#endif
static int smbita_attract_destination(int submode) {
    /* mode.c: DEMO_INIT=7, TITLE_REINIT=21. Use the complete native title
     * initializer, which owns event teardown, title assets and camera setup. */
    return !SMBITA_ENABLE_ATTRACT_PLAYBACK && submode==7 ? 21:submode;
}
static int smbita_attract_title_timer(int timer,int pending_main,int pending_sub,unsigned course_flags) {
    /* Hold before the automatic fade at 30. Explicit Start/mode transitions
     * retain their timer; never synthesize input or stop the normal title tick. */
    if(!SMBITA_ENABLE_ATTRACT_PLAYBACK && pending_main==-1 && pending_sub==-1 &&
       !(course_flags&2u) && timer<=31)return 32;
    return timer;
}
#endif
