#!/usr/bin/env python3
"""Generate an original two-segment relocatable PRX fixture with real PSP tables."""
import struct
import sys
from pathlib import Path

provider = sys.argv[2] == 'provider'
display = sys.argv[2] == 'display'
ge = sys.argv[2] == 'ge'
audio = sys.argv[2] == 'audio'
srcaudio = sys.argv[2] == 'srcaudio'
sas = sys.argv[2] == 'sas'
atrac = sys.argv[2] == 'atrac'
avc = sys.argv[2] == 'avc'
mpeg_audio = sys.argv[2] == 'mpeg_audio'
umd = sys.argv[2] == 'umd'
firmware = sys.argv[2] == 'firmware'
exitgame = sys.argv[2] == 'exitgame'
managed = sys.argv[2] == 'managed'
osk = sys.argv[2] == 'osk'
message = sys.argv[2] == 'message'
rtc = sys.argv[2] == 'rtc'
sync_cancel = sys.argv[2] in ('sync_cancel', 'mutex', 'fpl')
mutex = sys.argv[2] == 'mutex'
fpl = sys.argv[2] == 'fpl'
savedata = sys.argv[2] == 'savedata'
network = sys.argv[2] == 'network'
resolver = sys.argv[2] == 'resolver'
adhocctl = sys.argv[2] == 'adhocctl'
inet_udp = sys.argv[2] == 'inet_udp'
inet_tcp = sys.argv[2] == 'inet_tcp'
apctl = sys.argv[2] == 'apctl'
interrupt = sys.argv[2] == 'interrupt'
mpeg = sys.argv[2] == 'mpeg'
text = bytearray(0xc0 if mpeg or apctl else 0x50)
data = bytearray(0x100)
rels = []

def u32(buf, offset, value):
    struct.pack_into('<I', buf, offset, value)

def pointer(offset, value, segment):
    u32(data, offset, value)
    rels.append((offset, 2 | (1 << 8) | (segment << 16)))

if provider:
    # Save RA and original argument on guest stack, block for 5us, return a0+7.
    code = [0x27bdfff0, 0xafbf000c, 0xafa40008, 0x0c000010, 0x24040005,
            0x8fa80008, 0x8fbf000c, 0x25020007, 0x03e00008, 0x27bd0010]
    rels.append((12, 4))
elif interrupt:
    # Native interrupt ABI: (subinterrupt, common), store count and query mask.
    code = [0x27bdfff0,0xafbf000c,0xafa50008,0xaca40000,0xaca50004,
            0xaca60010,0x8ca80008,0x25080001,0xaca80008,0x0c000010,0,0x8fa50008,0xaca2000c,0x8fbf000c,0x03e00008,0x27bd0010]
    rels.append((36,4))
elif managed:
    # Real module_start writes its argument, blocks on a guest delay and returns 0.
    # module_stop at +0x30 writes another value and returns 0.
    code = [0x27bdfff0,0xafbf000c,0x24081111,0xaca80000,0x0c000010,0x24040005,
            0x8fbf000c,0x24020000,0x03e00008,0x27bd0010,0,0,
            0x24082222,0xaca80000,0x03e00008,0x24020000]
    rels.append((16,4))
elif exitgame:
    # a2 is an output marker (callback common argument). Code after exit must not run.
    code = [0x24080001,0xacc80000,0x0c000010,0,0x24080002,0xacc80000,0x03e00008,0]
    rels.append((8,4))
elif firmware:
    # nickname buffer from a0; call sysparam then libc time with null output.
    code = [0x27bdfff0,0xafbf000c,0x00802821,0x24040001,0x0c000010,0x24060020,0x0c000012,0x24040000,0x8fbf000c,0x03e00008,0x27bd0010]
    rels.extend([(16,4),(24,4)])
elif umd or mpeg_audio or osk or message or savedata or network or rtc or sync_cancel:
    # Guest passes desired status and timeout; return real kernel wait result.
    code = [0x27bdfff0,0xafbf000c,0x0c000010,0,0x8fbf000c,0x03e00008,0x27bd0010]
    rels.append((8,4))
elif adhocctl:
    # Branch seed for a distinct native event handler at +0x24. The caller
    # uses a nonzero group address, the handler writes event/error and count.
    code = [0x10800008,0,0x27bdfff0,0xafbf000c,0x0c000010,0,0x8fbf000c,0x03e00008,0x27bd0010,
            0xacc40000,0xacc50004,0x8cc80008,0x25080001,0xacc80008,0x03e00008,0]
    rels.append((16,4))
elif mpeg:
    # Native ringbuffer callback reachable as a separate branch target.
    code = [0x10800017,0,0x27bdfff0,0xafbf000c,0x0c000010,0,0x8fbf000c,0x03e00008,0x27bd0010]
    code += [0]*(24-len(code))
    code += [0x27bdfff0,0xafbf000c,0xac860000,0xac850004,0xafa50008,0xafa60004,0x0c000012,0x24040005,0x8fa20008,0x8fa80004,0x05000006,0,0x15000005,0,0x24420001,0x10000002,0,0x01001021,0x8fbf000c,0x03e00008,0x27bd0010]
    rels.extend([(16,4),(0x78,4)])
elif apctl:
    code = [0x10800013,0,0x27bdfff0,0xafbf000c,0x0c000010,0,0x8fbf000c,0x03e00008,0x27bd0010]
    code += [0]*(20-len(code))
    # Five o32 args; the fifth is the log pointer on the guest stack.
    code += [0x8fa80010,0x8d090000,0x00095100,0x01485021,0xad440004,0xad450008,0xad46000c,0xad470010,0x25290001,0xad090000,0x03e00008,0]
    rels.append((16,4))
elif inet_tcp:
    code = [0x27bdfff0,0xafbf000c,0x0c000010,0,0x8fbf000c,0x03e00008,0x27bd0010]
    rels.append((8,4))
elif inet_udp:
    # Preserve RA and forward the two o32 stack arguments of Sendto.
    code = [0x27bdffe0,0xafbf001c,0x8fa80030,0xafa80010,0x8fa80034,0xafa80014,
            0x0c000010,0,0x8fbf001c,0x03e00008,0x27bd0020]
    rels.append((24,4))
elif atrac or avc or resolver:
    # Preserve RA and copy caller's fifth argument to the callee stack slot.
    code = [0x27bdffe0,0xafbf001c,0x8fa80030,0xafa80010,0x0c000010,0,
            0x8fbf001c,0x03e00008,0x27bd0020]
    rels.append((16,4))
elif sas:
    # Grain mixing is a real firmware call from translated native guest code.
    code = [0x27bdfff0,0xafbf000c,0x0c000010,0,0x8fbf000c,0x03e00008,0x27bd0010]
    rels.append((8,4))
elif srcaudio:
    # Queue two SRC buffers, second blocks for first DMA completion.
    code = [0x27bdfff0,0xafbf000c,0xafa50008,0x0c000010,0,
            0x8fa50008,0x24a50100,0x0c000010,0x34048000,0x8fbf000c,0x03e00008,0x27bd0010]
    rels.extend([(12,4),(28,4)])
elif audio:
    # Two blocking audio writes; second must wait for first buffer to drain.
    code = [0x27bdfff0,0xafbf000c,0xafa40008,0x00803021,0x24040000,
            0x0c000010,0x34058000,0x8fa60008,0x24c60100,0x24040000,
            0x0c000010,0x34058000,0x8fbf000c,0x03e00008,0x27bd0010]
    rels.extend([(20,4),(40,4)])
elif ge:
    # Enqueue guest GE list, then block until it finishes.
    code = [0x27bdfff0,0xafbf000c,0x24050000,0x2406ffff,0x0c000010,0x24070000,
            0x00402021,0x0c000012,0x24050000,0x8fbf000c,0x03e00008,0x27bd0010]
    rels.extend([(16,4),(28,4)])
elif display:
    # Wait for VBlank, read one controller sample, read again (blocking until
    # new sample), and return to the original thread continuation.
    code = [0x27bdfff0, 0xafbf000c, 0xafa40008, 0x0c000010, 0,
            0x8fa40008, 0x0c000012, 0x24050001, 0x8fa40008, 0x24840010,
            0x0c000012, 0x24050001, 0x8fbf000c, 0x03e00008, 0x27bd0010]
    rels.extend([(12, 4), (24, 4), (40, 4)])
else:
    # Keep original return PC; call native export with incremented argument,
    # pass result to a HLE import, then add both results and return.
    # HLE import reached via an indirect JR tail call in a local helper.
    code = [0x03e08021, 0x0c000010, 0x24840001, 0x00408821,
            0x3c190000, 0x27390048, 0x0c00000e, 0x02202021,
            0x00511021, 0x02000008, 0, 0, 0, 0, 0x03200008, 0]
    rels.extend([(4, 4), (16, 5), (20, 6), (24, 4)])
for i, word in enumerate(code):
    u32(text, i*4, word)
u32(text, 0x40, 0x03e00008)
u32(text, 0x48, 0x03e00008)
data[4:12] = b'provider' if provider else (b'display\0' if display else b'importer')
# Resident libraries in the second loadable segment.
lib1 = b'sceRtc\0' if rtc else b'sceMpeg\0' if mpeg or avc or mpeg_audio else b'Kernel_Library\0' if interrupt else b'LoadExecForUser\0' if exitgame else b'sceNetAdhoc\0' if network else b'sceNetResolver\0' if resolver else b'sceNetAdhocctl\0' if adhocctl else b'sceNetInet\0' if inet_udp or inet_tcp else b'sceNetApctl\0' if apctl else b'sceUtility\0' if firmware or osk or message or savedata else b'sceUmdUser\0' if umd else b'sceAtrac3plus\0' if atrac else b'sceSasCore\0' if sas else b'sceAudio\0' if audio or srcaudio else b'sceGe_user\0' if ge else (b'sceDisplay\0' if display else b'FixtureNative\0')
data[0x40:0x40+len(lib1)] = lib1
lib = b'UtilsForUser\0' if firmware else b'ThreadManForUser\0' if provider or mpeg or managed or sync_cancel else (b'sceGe_user\0' if ge else (b'sceCtrl\0' if display else b'FixtureHle\0'))
data[0x50:0x50+len(lib)] = lib
# module info GP remains zero; export table only for provider.
if provider:
    pointer(36, 0xc0, 1); pointer(40, 0xd0, 1)
    pointer(0xc0, 0x40, 1)
    data[0xc8] = 4; struct.pack_into('<H', data, 0xca, 1)
    pointer(0xcc, 0xd0, 1)
    u32(data, 0xd0, 0x1234abcd); pointer(0xd4, 0, 0)
if managed:
    pointer(36, 0xc0, 1); pointer(40, 0xd0, 1)
    data[0xc8] = 4; struct.pack_into('<H', data, 0xca, 2)
    pointer(0xcc, 0xd0, 1)
    u32(data,0xd0,0xd632acdb);u32(data,0xd4,0xcee8593c)
    pointer(0xd8,0,0);pointer(0xdc,0x30,0)
pointer(44, 0x80, 1); pointer(48, 0x94 if provider or audio or srcaudio or sas or atrac or avc or mpeg_audio or umd or interrupt or exitgame or managed or osk or message or rtc or sync_cancel or savedata or network or resolver or adhocctl or inet_udp or inet_tcp or apctl else 0xa8, 1)
# Import table entries with distinct library names/NIDs.
def imp(offset, lib_offset, nid_offset, nid, stub):
    pointer(offset, lib_offset, 1)
    data[offset+8] = 5
    struct.pack_into('<H', data, offset+10, 1)
    pointer(offset+12, nid_offset, 1); pointer(offset+16, stub, 0)
    u32(data, nid_offset, nid)
if provider:
    imp(0x80, 0x50, 0xb0, 0xCEADEB47, 0x40)
elif interrupt:
    imp(0x80,0x40,0xb0,0xB55249D2,0x40)
elif managed:
    imp(0x80,0x50,0xb0,0xceadeb47,0x40)
elif exitgame:
    imp(0x80,0x40,0xb0,0x05572a5f,0x40)
elif firmware:
    imp(0x80,0x40,0xb0,0x34b78343,0x40)
    imp(0x94,0x50,0xb4,0x27cc57f0,0x48)
elif adhocctl:
    imp(0x80,0x40,0xb0,0x0ad043ed,0x40)
elif apctl:
    imp(0x80,0x40,0xb0,0xcfb957c6,0x40)
elif inet_tcp:
    imp(0x80,0x40,0xb0,0xdb094e1b,0x40)
elif inet_udp:
    imp(0x80,0x40,0xb0,0x05038fc7,0x40)
elif resolver:
    imp(0x80,0x40,0xb0,0x224c5f44,0x40)
elif network:
    imp(0x80,0x40,0xb0,0x6f92741b,0x40)
elif savedata:
    imp(0x80,0x40,0xb0,0xd4b95ffb,0x40)
elif rtc:
    imp(0x80,0x40,0xb0,0x6ff40acc,0x40)
elif sync_cancel:
    imp(0x80,0x50,0xb0,0xd979e9bf if fpl else 0xb011b11f if mutex else 0x8ffdf9a2,0x40)
elif message:
    imp(0x80,0x40,0xb0,0x95fc253b,0x40)
elif osk:
    imp(0x80,0x40,0xb0,0x4b85c861,0x40)
elif umd:
    imp(0x80,0x40,0xb0,0x56202973,0x40)
elif mpeg:
    imp(0x80,0x40,0xb0,0xB240A59E,0x40)
    imp(0x94,0x50,0xb4,0xCEADEB47,0x48)
elif avc:
    imp(0x80,0x40,0xb0,0x0e3c2e9d,0x40)
elif mpeg_audio:
    imp(0x80,0x40,0xb0,0x800c44df,0x40)
elif atrac:
    imp(0x80,0x40,0xb0,0x6a8c3cd5,0x40)
elif sas:
    imp(0x80,0x40,0xb0,0xa3589d81,0x40)
elif srcaudio:
    imp(0x80,0x40,0xb0,0xe0727056,0x40)
elif audio:
    imp(0x80,0x40,0xb0,0x136caf51,0x40)
elif ge:
    imp(0x80,0x40,0xb0,0xAB49E76A,0x40)
    imp(0x94,0x50,0xb4,0x03444EB4,0x48)
elif display:
    imp(0x80, 0x40, 0xb0, 0x984C27E7, 0x40)
    imp(0x94, 0x50, 0xb4, 0x1F803938, 0x48)
else:
    imp(0x80, 0x40, 0xb0, 0x1234abcd, 0x40)
    imp(0x94, 0x50, 0xb4, 0xaabbccdd, 0x48)
# ELF32: two PT_LOAD segments, five section records. PSP relocations reference
# segment indexes in bits 8-15 (patch) and 16-23 (target).
strings = b'\0.text\0.rodata.sceModuleInfo\0.rel.psp\0.shstrtab\0'
relbytes = b''.join(struct.pack('<II', *r) for r in rels)
textoff, dataoff, reloff = 0x100, 0x200, 0x300
stroff = reloff+len(relbytes)
shoff = (stroff+len(strings)+3)&~3
out = bytearray(shoff+5*40)
out[:16] = b'\x7fELF\x01\x01\x01'+bytes(9)
struct.pack_into('<HHIIIIIHHHHHH', out, 16, 0xffa0, 8, 1, 0, 52, shoff, 0, 52, 32, 2, 40, 5, 4)
struct.pack_into('<8I', out, 52, 1, textoff, 0, 0, len(text), len(text), 5, 16)
struct.pack_into('<8I', out, 84, 1, dataoff, 0x1000, 0x1000, len(data), len(data), 6, 16)
out[textoff:textoff+len(text)] = text
out[dataoff:dataoff+len(data)] = data
out[reloff:reloff+len(relbytes)] = relbytes
out[stroff:stroff+len(strings)] = strings
for idx, row in enumerate([
    [0]*10,
    [strings.index(b'.text'), 1, 6, 0, textoff, len(text), 0, 0, 4, 0],
    [strings.index(b'.rodata.sceModuleInfo'), 1, 2, 0x1000, dataoff, 52, 0, 0, 4, 0],
    [strings.index(b'.rel.psp'), 0x700000a0, 0, 0, reloff, len(relbytes), 0, 0, 4, 8],
    [strings.index(b'.shstrtab'), 3, 0, 0, stroff, len(strings), 0, 0, 1, 0]
]):
    struct.pack_into('<10I', out, shoff+idx*40, *row)
Path(sys.argv[1]).write_bytes(out)
