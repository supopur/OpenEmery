#!/usr/bin/env python3
"""Parse .vmo skeletal animation files and survey a folder.

Usage:
  python3 -I tools/vmo_survey.py <file.vmo>            dump header, clips, bones and sample transforms
  python3 -I tools/vmo_survey.py --survey <dir>        parse every .vmo, report completeness and failures

Format summary (see docs/formats/vmo.md):
  Header (16 bytes): magic ("VMOTA" or "VMOTC"), u8 version, u16 nClips, u32 totalFrames, u32 nBones
  Clip * nClips:
    cstr name, 17 reserved bytes, u16 nFrames, u16 nBones
    bbox[nFrames]: 6*i16 (12 B) for VMOTA, 6*i32 (24 B) for VMOTC
    u32 intervals_ms[max(0, nFrames - 1)]
    u32 flag (1), 24*nFrames bytes (all zero)
    Bone * nBones: cstr name, (16 * f32 row-major 4x4 local matrix) * nFrames
"""
import collections
import os
import struct
import sys
import zlib

CONTAINER_MAGIC = b"\xd3\xc0\x37\x13"
CONTAINER_HEADER_SIZE = 20


class ParseError(Exception):
    pass


def unwrap_container(data):
    """Unwrap the 0x1337C0D3 compressed container if present."""
    if not data.startswith(CONTAINER_MAGIC):
        return data, False
    if len(data) < CONTAINER_HEADER_SIZE:
        raise ParseError("truncated container header")
    _, _, size, _, _ = struct.unpack_from("<4sIIII", data, 0)
    d = zlib.decompressobj()
    try:
        out = d.decompress(data[CONTAINER_HEADER_SIZE:])
    except zlib.error as e:
        raise ParseError(f"container zlib error: {e}") from e
    if len(out) < size:
        raise ParseError(f"container short payload: {len(out)} < {size}")
    return out[:size], True


class Reader:
    def __init__(self, data):
        self.d = data
        self.i = 0

    def remaining(self):
        return len(self.d) - self.i

    def unpack(self, fmt):
        sz = struct.calcsize(fmt)
        if self.i + sz > len(self.d):
            raise ParseError(f"EOF reading {fmt} at {self.i:#x}")
        vals = struct.unpack_from(fmt, self.d, self.i)
        self.i += sz
        return vals

    def take(self, n):
        if self.i + n > len(self.d):
            raise ParseError(f"EOF reading {n} bytes at {self.i:#x}")
        chunk = self.d[self.i:self.i + n]
        self.i += n
        return chunk

    def cstr(self):
        nul = self.d.find(0, self.i)
        if nul < 0:
            raise ParseError(f"unterminated string at {self.i:#x}")
        s = self.d[self.i:nul].decode("latin1")
        self.i = nul + 1
        return s


def parse_vmo(raw):
    data, containerized = unwrap_container(raw)
    r = Reader(data)
    magic_bytes = r.take(5)
    if magic_bytes not in (b"VMOTA", b"VMOTC"):
        raise ParseError(f"bad magic {magic_bytes!r} at 0x0")
    magic = magic_bytes.decode("ascii")
    ver, nclips, total_frames, nbones = r.unpack("<BHII")
    bbox_fmt = "<6h" if magic == "VMOTA" else "<6i"

    clips = []
    sum_frames = 0
    for ci in range(nclips):
        cname = r.cstr()
        pad17 = r.take(17)
        cf, cb = r.unpack("<HH")
        if cb != nbones:
            raise ParseError(f"clip[{ci}] '{cname}' nBones={cb} != header {nbones} at {r.i - 2:#x}")
        sum_frames += cf
        bboxes = [r.unpack(bbox_fmt) for _ in range(cf)]
        intervals = list(r.unpack(f"<{cf - 1}I")) if cf > 1 else []
        u_flag = r.unpack("<I")[0]
        extra = r.take(cf * 24)
        bones = []
        for _ in range(cb):
            bname = r.cstr()
            mats = [r.unpack("<16f") for _ in range(cf)]
            bones.append({"name": bname, "matrices": mats})
        clips.append({
            "name": cname,
            "pad17_nonzero": any(pad17),
            "n_frames": cf,
            "n_bones": cb,
            "bboxes": bboxes,
            "intervals_ms": intervals,
            "u_flag": u_flag,
            "extra_nonzero": any(extra),
            "bones": bones,
        })

    if sum_frames != total_frames:
        raise ParseError(f"sum(clip_frames)={sum_frames} != header totalFrames={total_frames} at {r.i:#x}")
    if r.remaining() != 0:
        raise ParseError(f"{r.remaining()} trailing bytes at {r.i:#x}")

    return {
        "containerized": containerized,
        "magic": magic,
        "version": ver,
        "n_clips": nclips,
        "total_frames": total_frames,
        "n_bones": nbones,
        "clips": clips,
    }


def dump_vmo(path):
    with open(path, "rb") as f:
        vmo = parse_vmo(f.read())
    print(f"file: {path}")
    print(f"magic={vmo['magic']} version={vmo['version']} clips={vmo['n_clips']} "
          f"total_frames={vmo['total_frames']} bones={vmo['n_bones']} containerized={vmo['containerized']}")
    if vmo["clips"]:
        bnames = [b["name"] for b in vmo["clips"][0]["bones"]]
        print(f"bones ({len(bnames)}): {', '.join(bnames)}")
    for ci, c in enumerate(vmo["clips"]):
        dur = sum(c["intervals_ms"])
        flags = []
        if c["pad17_nonzero"]:
            flags.append("pad17_nz")
        if c["u_flag"] != 1:
            flags.append(f"u_flag={c['u_flag']}")
        if c["extra_nonzero"]:
            flags.append("extra_nz")
        flag_str = f" [{', '.join(flags)}]" if flags else ""
        print(f"  clip[{ci:3d}] {c['name']:24s} frames={c['n_frames']:3d} duration={dur:5d}ms "
              f"bbox0={c['bboxes'][0] if c['bboxes'] else None}{flag_str}")
    if vmo["clips"] and vmo["clips"][0]["bones"]:
        print("sample clip[0] frame[0] bone translations:")
        for b in vmo["clips"][0]["bones"][:8]:
            m = b["matrices"][0]
            print(f"    {b['name']:16s} t=({m[3]:9.4f}, {m[7]:9.4f}, {m[11]:9.4f})")
        if len(vmo["clips"][0]["bones"]) > 8:
            print(f"    ... ({len(vmo['clips'][0]['bones'])} bones total)")


def survey_dir(root):
    ok, fails = 0, []
    magics = collections.Counter()
    versions = collections.Counter()
    u_flags = collections.Counter()
    pad17_nz = 0
    extra_nz = 0
    bad_bottom_rows = 0
    total_clips = 0
    total_mats = 0
    containerized = 0

    for dp, _, fs in os.walk(root):
        if ".git" in dp.split(os.sep):
            continue
        for f in sorted(fs):
            if not f.lower().endswith(".vmo"):
                continue
            p = os.path.join(dp, f)
            try:
                with open(p, "rb") as fh:
                    vmo = parse_vmo(fh.read())
                ok += 1
                magics[vmo["magic"]] += 1
                versions[vmo["version"]] += 1
                if vmo["containerized"]:
                    containerized += 1
                for c in vmo["clips"]:
                    total_clips += 1
                    u_flags[c["u_flag"]] += 1
                    if c["pad17_nonzero"]:
                        pad17_nz += 1
                    if c["extra_nonzero"]:
                        extra_nz += 1
                    for b in c["bones"]:
                        for m in b["matrices"]:
                            total_mats += 1
                            if m[12:16] != (0.0, 0.0, 0.0, 1.0):
                                bad_bottom_rows += 1
            except (ParseError, OSError) as e:
                fails.append((p, str(e)))

    print(f"parsed {ok}, failed {len(fails)} (containerized={containerized})")
    print(f"  magics={dict(magics)} versions={dict(versions)} clips={total_clips} matrices={total_mats}")
    print(f"  u_flags={dict(u_flags)} pad17_nz={pad17_nz} extra_nz={extra_nz} bad_bottom_rows={bad_bottom_rows}")
    if fails:
        reasons = collections.Counter(e.split(" at ")[0] for _, e in fails)
        for why, n in reasons.most_common(15):
            print(f"  {n:5d}  {why}")
        for p, e in fails[:10]:
            print(f"  fail: {p}: {e}")


def main():
    args = sys.argv[1:]
    if len(args) == 2 and args[0] == "--survey":
        survey_dir(args[1])
    elif len(args) == 1 and args[0] not in ("-h", "--help"):
        dump_vmo(args[0])
    else:
        print(__doc__)
        sys.exit(1)


if __name__ == "__main__":
    main()
