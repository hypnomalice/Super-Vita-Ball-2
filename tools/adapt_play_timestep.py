"""Put the optional extra tick at the Main Game simulation boundary."""

import argparse
from pathlib import Path


def adapt(source):
    begin = '        PERF_TIMED(5, mode_tick());'
    end = '        PERF_TIMED(10, fn_1_D27E4(0xFFFFDF));'
    if source.count(begin) != 1 or source.count(end) != 1:
        raise ValueError('Review the Main Game simulation boundary')
    before = '''        const unsigned play_ticks = smbita_plan_play_ticks
            ? smbita_plan_play_ticks((g_some_other_flags & 0xA) == 0) : 1u;
'''
    after = '''
        if (play_ticks == 2 && !(g_some_other_flags & 0xA) && smbita_play_extra_allowed())
        {
            ++frame_counter;
            ++g_font_char_var_3[0];
            input_poll_gc_pads();
            process_inputs();
            mode_tick();
            pool_tick();
            fn_1_D27E4(0xFFFFEF);
            tick_events();
            fn_1_D27E4(0xFFFFDF);
            smbita_play_extra_tick();
        }'''
    return '''extern unsigned smbita_plan_play_ticks(int active) __attribute__((weak));
extern int smbita_play_extra_allowed(void) __attribute__((weak));
extern void smbita_play_extra_tick(void) __attribute__((weak));
extern void input_poll_gc_pads(void);
''' + source.replace(begin, before + begin).replace(end, end + after)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    args.destination.parent.mkdir(parents=True, exist_ok=True)
    args.destination.write_text(adapt(args.source.read_text()))
