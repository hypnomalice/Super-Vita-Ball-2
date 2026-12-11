"""Check shader-visible vertex bytes and GPU ring boundaries."""
from pathlib import Path
from tempfile import TemporaryDirectory

from check_cached_draws import ROOT, compile_run
from check_draw_reuse import function


if __name__ == '__main__':
    source = (ROOT / 'src/gx_gxm.c').read_text()
    with TemporaryDirectory() as tmp:
        compile_run(Path(tmp), 'vertex-upload', '''
#include <assert.h>
#include <stdint.h>
#include <string.h>
''' + function(source, 'copy_dynamic_vertices') + '''
int main(void) {
    uint8_t src[33 * 64], dst[sizeof src + 8];
    for (unsigned i = 0; i < sizeof src; ++i) src[i] = i * 17u;
    for (unsigned n = 0; n <= 33; ++n) {
        for (unsigned size = 0; size <= 64; ++size) {
            memset(dst, 0xe3, sizeof dst);
            copy_dynamic_vertices(dst + 4, src, n, size);
            unsigned prefix = size ? size : 64;
            for (unsigned v = 0; v < n; ++v)
                assert(!memcmp(dst + 4 + v * 64, src + v * 64, prefix));
            for (unsigned i = 0; i < 4; ++i) assert(dst[i] == 0xe3);
            for (unsigned i = 4 + n * 64; i < sizeof dst; ++i) assert(dst[i] == 0xe3);
        }
    }
}
''')
    print('Verified shader-visible vertex bytes at all prefix sizes and ring boundaries')
