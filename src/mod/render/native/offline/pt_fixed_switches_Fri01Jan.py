# (Fri 1 Jan 2027, pdz_pt_fixed_switches_Fri01Jan) The fixed set of the path tracing programs: the switch words' fixed parts,
# read from THE ONE TABLE (native_pt_fixed_switches_Fri01Jan.h, between its two marks), are written into a program's text as
# numbers. Called by pt_dxil_Sun06Dec.py for a program that carries the option PDZ_FIXED_SWITCHES=1. Nothing else changes in
# the text: the same rays, the same maths; only questions whose answer is in the table are answered here.
#
# What is done to the text:
#   - in the constant block C, a word of the table is renamed <word>_live (the block's layout stays as it is);
#   - after the block, the word comes back under its own name: its fixed parts as numbers, its other parts from <word>_live;
#   - where the text reads a float's whole number as  uint(<word>.<c> + 0.5)  it reads the number itself (a float carries its
#     fixed bits only as a number: the compiler cannot look through the float otherwise).
import re
import struct


def read_table(header_path):
    src = open(header_path, encoding='utf-8').read()
    body = src[src.index('// PDZ_FIXED_TABLE_BEGIN'):src.index('// PDZ_FIXED_TABLE_END')]
    words = []
    comp = r'\{\s*(kLive|kWhole|kBits)\s*,\s*(0x[0-9A-Fa-f]+u|0)\s*,\s*(0x[0-9A-Fa-f]+u|0)\s*\}'
    for m in re.finditer(r'\{"(\w+)",\s*(\d+),\s*\'([fu])\',\s*\{' + r'\s*,\s*'.join([comp] * 4) + r'\}\}', body):
        g = m.groups()
        comps = [(g[3 + 3 * i], int(g[4 + 3 * i].rstrip('u'), 16), int(g[5 + 3 * i].rstrip('u'), 16)) for i in range(4)]
        words.append((g[0], int(g[1]), g[2], comps))
    if len(words) != body.count('{"'):
        raise SystemExit('pt_fixed_switches: a line of the table was not understood (%d of %d)' % (len(words), body.count('{"')))
    return words


def read_live(header_path):
    """the passes that keep a word live although the table has it fixed: {pass: [word, ...]} (the header's second marked part)"""
    src = open(header_path, encoding='utf-8').read()
    body = src[src.index('// PDZ_FIXED_LIVE_BEGIN'):src.index('// PDZ_FIXED_LIVE_END')]
    live = {}
    for m in re.finditer(r'^\s*//\s*(\w+)\s*:\s*([\w ]+?)\s*$', body, re.M):
        live[m.group(1)] = m.group(2).split()
    return live


def _float_text(bits):
    v = struct.unpack('<f', struct.pack('<I', bits))[0]
    t = '%.9g' % v
    if struct.unpack('<I', struct.pack('<f', float(t)))[0] != bits:
        raise SystemExit('pt_fixed_switches: %08X does not come back from its text %s' % (bits, t))
    return t if ('.' in t or 'e' in t) else t + '.0'


def apply(text, words, leave_live=()):
    words = [w for w in words if w[0] not in leave_live]
    b0 = text.index('cbuffer C : register(b0)')
    b1 = text.index('};', b0)
    block = text[b0:b1]
    # the block's own layout, to prove each word's byte
    off, at = 0, {}
    for line in block.splitlines():
        m = re.match(r'\s*(float4|uint4)\s+(\w+)(?:\[(\d+)\])?;', line)
        if m:
            at[m.group(2)] = (off, m.group(1))
            off += 16 * int(m.group(3) or 1)
    decl, rest = [], text[b1 + 2:]
    for name, byte, typ, comps in words:
        if all(k == 'kLive' for k, _, _ in comps):
            continue
        want = 'float4' if typ == 'f' else 'uint4'
        if name not in at or at[name] != (byte, want):
            raise SystemExit('pt_fixed_switches: the table says %s is a %s at byte %d, the program text says %s' % (name, want, byte, at.get(name)))
        block, n = re.subn(r'^(\s*)%s(\s+)%s;' % (want, name), r'\g<1>%s\g<2>%s_live;' % (want, name), block, flags=re.M)
        if n != 1:
            raise SystemExit('pt_fixed_switches: %s is not once in the block (%d)' % (name, n))
        parts, const = [], True
        for i, (kind, mask, value) in enumerate(comps):
            c = 'xyzw'[i]
            if kind == 'kLive':
                parts.append('%s_live.%s' % (name, c))
                const = False
            elif kind == 'kWhole':
                if typ == 'u':
                    parts.append('0x%Xu' % value)
                else:
                    parts.append(_float_text(value))
                    v = struct.unpack('<f', struct.pack('<I', value))[0]
                    if v == int(v) and 0 <= v < 16777216:
                        rest = re.sub(r'\buint\(\s*%s\.%s\s*\+\s*0\.5\s*\)' % (name, c), '%uu' % int(v), rest)
            else:
                const = False
                if typ == 'u':
                    parts.append('((%s_live.%s & 0x%Xu) | 0x%Xu)' % (name, c, ~mask & 0xFFFFFFFF, value))
                else:
                    if mask >> 24 or value & ~mask:
                        raise SystemExit('pt_fixed_switches: %s.%s: a float carries 24 bits, and the value must lie in the mask' % (name, c))
                    decl.append('static uint pdzf_%s_%s = (uint(%s_live.%s + 0.5) & 0x%Xu) | 0x%Xu;' % (name, c, name, c, ~mask & 0xFFFFFF, value))
                    parts.append('float(pdzf_%s_%s)' % (name, c))
                    rest = re.sub(r'\buint\(\s*%s\.%s\s*\+\s*0\.5\s*\)' % (name, c), 'pdzf_%s_%s' % (name, c), rest)
        decl.append('static %s%s %s = %s(%s);' % ('const ' if const else '', want, name, want, ', '.join(parts)))
    head = '// (pdz_pt_fixed_switches_Fri01Jan) the fixed set: the switch words of native_pt_fixed_switches_Fri01Jan.h as numbers\n'
    return text[:b0] + block + '};\n' + head + '\n'.join(decl) + '\n' + rest
