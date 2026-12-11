"""Check native-world winding, face order, colours, and fallback boundaries."""
import struct
from build_world_packets import pack_shape, triangles


def main():
    assert list(triangles(0x98,5)) == [(0,1,2),(2,1,3),(2,3,4)]
    assert list(triangles(0xa0,5)) == [(0,1,2),(0,2,3),(0,3,4)]
    assert list(triangles(0x90,8)) == [(0,1,2),(3,4,5)]
    assert list(triangles(0x80,5)) == [(0,1,2),(0,2,3)]
    raw=b"".join(struct.pack(">8h",8192*i,0,0,0,16384,0,4096,-2048) for i in range(4))
    dl=b"\x99\x00\x04"+raw
    stream=pack_shape(dl+dl,False,[(0,0,len(dl)),(1,len(dl),len(dl))],0x2600)
    vertices=list(struct.iter_unpack("<16f",stream))
    assert [v[0] for v in vertices] == [0,1,2,2,1,3,1,0,2,1,2,3]
    assert all(v[1:] == (0,0,0,1,0,1,1,1,1,0.5,-0.25,0,0,0,0) for v in vertices)
    assert not pack_shape(b"\x81"+dl[1:],False,[(0,0,len(dl))],0x2600)
    assert not pack_shape(dl,False,[(0,0,len(dl))],0x2601)
    print("Native-world primitive, 2-face winding, fixed-point attributes and fallback checks passed")


if __name__ == "__main__":
    main()
