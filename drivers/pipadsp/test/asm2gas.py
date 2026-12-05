#!/usr/bin/env python3
"""asm2gas.py -- translation of pipadsp/dspsmc.asm (armasm64) to GNU as for the host twin on aarch64 (test/dspsmc_twin.c).

  python3 -I asm2gas.py <dspsmc.asm> <out.S>

Only the narrow subset that dspsmc.asm uses is translated (AREA, EXPORT, PROC/ENDP, labels in column 1, DCQ, LTORG,
END, ';' comments); instructions are carried over VERBATIM -- the twin executes the same sequence as the driver. Any
unknown directive is an error (exit 2), so that the translation does not silently swallow a new construct.
"""
import re, sys

INSN = re.compile(r'^(ldr|str|mov|movz|movk|movn|cmp|beq|bne|ldp|stp|smc|ret)\b', re.I)


def translate(src):
    out = ['// generated from dspsmc.asm by test/asm2gas.py -- do not edit', '.arch armv8-a']
    for n, line in enumerate(src.split('\n'), 1):
        code = line.split(';', 1)[0].rstrip()
        if not code.strip():
            continue
        if not code[0].isspace():                              # label in column 1 (possibly with a directive)
            parts = code.split(None, 1)
            lab, rest = parts[0], (parts[1].strip() if len(parts) > 1 else '')
            if rest.upper() == 'PROC':
                out += ['.type %s, %%function' % lab, '%s:' % lab]
            elif rest.upper().startswith('DCQ'):
                out += ['%s:' % lab, '.quad %s' % rest[3:].strip()]
            elif rest == '':
                out.append('%s:' % lab)
            else:
                raise ValueError('line %d: unknown labelled directive %r' % (n, code))
            continue
        t = code.strip()
        u = t.upper()
        if u.startswith('AREA'):
            m = re.match(r'AREA\s+\|([^|]+)\|\s*,\s*(CODE|DATA)\b.*ALIGN=(\d+)', t, re.I)
            if not m:
                raise ValueError('line %d: AREA %r' % (n, t))
            out += ['.data' if m.group(2).upper() == 'DATA' else '.text', '.balign %d' % (1 << int(m.group(3)))]
        elif u.startswith('EXPORT'):
            out.append('.global %s' % t.split()[1])
        elif u in ('ENDP', 'END'):
            continue
        elif u == 'LTORG':
            out.append('.ltorg')
        elif INSN.match(t):
            out.append('\t' + t)
        else:
            raise ValueError('line %d: unknown statement %r' % (n, t))
    out.append('.section .note.GNU-stack,"",%progbits')
    return '\n'.join(out) + '\n'


if __name__ == '__main__':
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(2)
    try:
        s = translate(open(sys.argv[1], encoding='utf-8').read())
    except ValueError as e:
        print('asm2gas:', e)
        sys.exit(2)
    open(sys.argv[2], 'w').write(s)
