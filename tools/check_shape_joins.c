#include "gx_strip_join.h"
#include <assert.h>
#include <stdio.h>

static size_t make(uint8_t *dl, unsigned op, unsigned count, unsigned first) {
    unsigned stride = op & 1 ? 6 : 12;
    dl[0] = op;
    dl[1] = 0;
    dl[2] = count;
    for (unsigned i = 0; i < count; ++i) memset(dl + 3 + i * stride, first + i, stride);
    return 3 + count * stride;
}

static void check(unsigned op, unsigned a, unsigned b) {
    uint8_t one[128], two[128], out[256];
    unsigned stride = op & 1 ? 6 : 12;
    size_t x = make(one, op, a, 1), y = make(two, op, b, 20);
    SmbitaStripJoin plan = {0}, write = {0};
    for (unsigned pass = 0; pass < 2; ++pass) {
        SmbitaStripJoin *join = pass ? &write : &plan;
        uint8_t *dst = pass ? out : NULL;
        assert(smbita_join_list(join, 512, one, x, dst, sizeof out));
        assert(smbita_join_list(join, 512, two, y, dst, sizeof out));
    }
    assert(plan.count == write.count && write.count == out[2]);
    if ((op & ~1u) == 0x98) {
        unsigned k = 0;
        for (unsigned i = 0; i + 2 < write.count; ++i) {
            unsigned u = out[3 + i * stride], v = out[3 + (i + 1) * stride], w = out[3 + (i + 2) * stride];
            if (u == v || v == w || u == w) continue;
            unsigned start = k < a - 2 ? 1 : 20;
            unsigned local = k < a - 2 ? k : k - (a - 2);
            assert(u == start + local && v == u + 1 && w == v + 1 && (local % 2) == (i % 2));
            ++k;
        }
        assert(k == a + b - 4);
    } else {
        assert(write.count == a + b);
    }
    assert(!memcmp(out + 3, one + 3, x - 3));
    assert(!memcmp(out + 3 + (write.count - b) * stride, two + 3, y - 3));
    SmbitaStripJoin bad = {0};
    assert(!smbita_join_list(&bad, 513, one, x, NULL, sizeof out));
    assert(!smbita_join_list(&bad, 512, one, x - 1, NULL, sizeof out));
    assert(!smbita_join_list(&bad, 512, one, x, NULL, x - 1));
}

static void check_back_faces(unsigned fmt, unsigned first_count, unsigned second_count) {
    uint8_t front[160], back[320], output[800];
    unsigned stride = fmt ? 6 : 12;
    size_t a = make(front,0x98+fmt,first_count,1);
    size_t b = make(back,0x98+fmt,second_count,20);
    b += make(back+b,0x98+fmt,5,40);
    SmbitaStripJoin joined = {0};
    assert(smbita_join_list(&joined,512,front,a,output,sizeof output));
    assert(smbita_join_oriented_list(&joined,512,back,b,output,sizeof output,1));
    unsigned seen = 0;
    for (unsigned i=0; i+2<joined.count; ++i) {
        unsigned x=output[3+i*stride], y=output[3+(i+1)*stride], z=output[3+(i+2)*stride];
        if (x==y || y==z || x==z) continue;
        unsigned start = x>=40 ? 40 : x>=20 ? 20 : 1;
        assert(y==x+1 && z==x+2);
        assert((i&1u) == (((x-start)&1u) ^ (start!=1)));
        ++seen;
    }
    assert(seen==first_count+second_count-1);
    joined=(SmbitaStripJoin){0};
    b=make(back,0x90+fmt,6,1);
    assert(smbita_join_oriented_list(&joined,512,back,b,output,sizeof output,1));
    for(unsigned i=0;i<6;++i) {
        unsigned original=(i/3)*3+(i%3==0?1:i%3==1?0:2);
        assert(!memcmp(output+3+i*stride,back+3+original*stride,stride));
    }
}

int main(void) {
    for (unsigned fmt = 0; fmt < 2; ++fmt) {
        check(0x98 + fmt, 3, 4);
        check(0x98 + fmt, 4, 3);
        check(0x90 + fmt, 3, 6);
        check(0x80 + fmt, 4, 8);
        check_back_faces(fmt,3,4);
        check_back_faces(fmt,4,3);
    }
    uint8_t bad[128];
    SmbitaStripJoin join = {0};
    size_t size = make(bad, 0x90, 8, 1);
    assert(!smbita_join_list(&join, 512, bad, size, NULL, 256));
    puts("GX joins preserve full vertex payloads and triangle winding in both formats; malformed inputs fall back.");
}
