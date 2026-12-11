#!/usr/bin/env python3
"""
65816 static recompiler for LoROM SNES games (the Strike Series SNES Collection). Modelled on the
6502 recompiler of the Double Dragon NES Collection.

Translates the game's 65816 code into C. Code is traced from the reset / NMI / IRQ vectors, from
jump tables found next to indirect jumps, and from entry points the game logged while running
(entries_found_*.txt). The 65816 decodes instructions differently depending on the M (accumulator
width) and X (index width) flags, so every block is keyed by (bank, address, M, X, E): REP / SEP
inside a block are followed statically, and a block that is entered with other flags than the ones
it was traced with is simply looked up again under the real flags. Anything not recompiled (code
copied to RAM, code reached only through computed jumps the tracer could not see) runs on the
interpreter, which is generated here from the very same instruction templates, so both paths behave
identically.

Several games go into one program: --prefix names each game's symbols (ds_recomp_table, ...) and
files (gen/ds_gen_*.c, gen/ds_table.c). The interpreter (gen/interp.c) is shared.

usage: recomp.py ROM OUTDIR --prefix P [--entries FILE ...] [--save-entries FILE] [--stub]
       recomp.py ROM - --dis BANK:ADDR[:N[:MX]]
"""
import argparse, hashlib, os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ops65816 import OPS, op_len, dis  # noqa: E402

MAX_INSNS = 128
MAX_TABLE = 64  # jump table entries followed next to JMP (abs,X) / JSR (abs,X)


def hexs(v, w=4):
    return '0x%0*X' % (w, v)


# ------------------------------------------------------------------ instruction templates
class Ctx:
    """Operand strings for one instruction. Recompiled code passes constants, the interpreter passes
    runtime variables: o8 / o16 / o24 operand, pc (instruction address), npc (next address), pb (code
    bank), e (emulation mode: '0' / '1' when known, else 'C.e')."""

    def __init__(self, o8, o16, o24, pc, npc, pb, e, const):
        self.o8, self.o16, self.o24, self.pc, self.npc, self.pb, self.e, self.const = o8, o16, o24, pc, npc, pb, e, const


def ea_of(mode, c):
    """C statement computing ea for a memory operand; returns (stmt, bank0): bank0 = the address
    wraps inside bank 0 (direct page / stack relative)"""
    db = '((uint32_t)C.db << 16)'
    if mode == 'dp':
        return 'ea = (uint16_t)(C.d + %s);' % c.o8, True
    if mode == 'dpx':
        return 'ea = (uint16_t)(C.d + %s + C.x);' % c.o8, True
    if mode == 'dpy':
        return 'ea = (uint16_t)(C.d + %s + C.y);' % c.o8, True
    if mode == 'sr':
        return 'ea = (uint16_t)(C.s + %s);' % c.o8, True
    if mode == 'dpi':
        return 'ea = %s | RD16B0((uint16_t)(C.d + %s));' % (db, c.o8), False
    if mode == 'dpix':
        return 'ea = %s | RD16B0((uint16_t)(C.d + %s + C.x));' % (db, c.o8), False
    if mode == 'dpiy':
        return 'ea = ((%s | RD16B0((uint16_t)(C.d + %s))) + C.y) & 0xFFFFFF;' % (db, c.o8), False
    if mode == 'dpil':
        return 'ea = RD24B0((uint16_t)(C.d + %s));' % c.o8, False
    if mode == 'dpily':
        return 'ea = (RD24B0((uint16_t)(C.d + %s)) + C.y) & 0xFFFFFF;' % c.o8, False
    if mode == 'sriy':
        return 'ea = ((%s | RD16B0((uint16_t)(C.s + %s))) + C.y) & 0xFFFFFF;' % (db, c.o8), False
    if mode == 'abs':
        return 'ea = %s | %s;' % (db, c.o16), False
    if mode == 'absx':
        return 'ea = ((%s | %s) + C.x) & 0xFFFFFF;' % (db, c.o16), False
    if mode == 'absy':
        return 'ea = ((%s | %s) + C.y) & 0xFFFFFF;' % (db, c.o16), False
    if mode == 'absl':
        return 'ea = %s;' % c.o24, False
    if mode == 'abslx':
        return 'ea = (%s + C.x) & 0xFFFFFF;' % c.o24, False
    raise ValueError(mode)


def rd(w16, b0):
    if not w16:
        return 'RD(ea)'
    return 'RD16B0((uint16_t)ea)' if b0 else 'RD16(ea)'


def wr(w16, b0, v):
    if not w16:
        return 'WR(ea, %s);' % v
    return ('WR16B0((uint16_t)ea, %s);' if b0 else 'WR16(ea, %s);') % v


BRANCH = {'BPL': '!C.n', 'BMI': 'C.n', 'BVC': '!C.v', 'BVS': 'C.v',
          'BCC': '!C.c', 'BCS': 'C.c', 'BNE': '!C.z', 'BEQ': 'C.z'}
ACC_OPS = {'ORA', 'AND', 'EOR', 'ADC', 'SBC', 'CMP', 'BIT', 'LDA', 'STA', 'STZ',
           'ASL', 'LSR', 'ROL', 'ROR', 'INC', 'DEC', 'TSB', 'TRB'}
IDX_OPS = {'LDX', 'LDY', 'STX', 'STY', 'CPX', 'CPY'}
SHIFTS = {'ASL', 'LSR', 'ROL', 'ROR', 'INC', 'DEC'}
IDXREG = {'LDX': 'x', 'LDY': 'y', 'STX': 'x', 'STY': 'y', 'CPX': 'x', 'CPY': 'y'}


def alu(mn, M, w16):
    """accumulator op with operand expression M (evaluated once)"""
    s = '16' if w16 else '8'
    if mn in ('ORA', 'AND', 'EOR'):
        o = {'ORA': '|', 'AND': '&', 'EOR': '^'}[mn]
        if w16:
            return 'C.a %s= %s; ZN16(C.a);' % (o, M)
        return '{ uint8_t r_ = (uint8_t)((uint8_t)C.a %s %s); C.a = (C.a & 0xFF00) | r_; ZN8(r_); }' % (o, M)
    if mn == 'ADC':
        return 'ADC%s(%s);' % (s, M)
    if mn == 'SBC':
        return 'SBC%s(%s);' % (s, M)
    if mn == 'CMP':
        return 'CMP%s(%s, %s);' % (s, 'C.a' if w16 else '(uint8_t)C.a', M)
    if mn == 'BIT':
        return 'BIT%s(%s);' % (s, M)
    if mn == 'LDA':
        if w16:
            return 'C.a = %s; ZN16(C.a);' % M
        return '{ uint8_t t_ = %s; C.a = (C.a & 0xFF00) | t_; ZN8(t_); }' % M
    raise ValueError(mn)


def emit(op, c, m, x):
    """C statements for one instruction with flags M=m, X=x (1 = 8 bit). Returns (lines, kind, m, x):
    kind 'seq' (falls through), 'branch' (conditional), 'end' (leaves the block), 'endw' (falls
    through, but the block ends after it: flags or interrupts may have changed), 'endf' (like endw
    and the M / X flags are unknown afterwards)."""
    mn, mode, cyc = OPS[op]
    wm, wx = not m, not x
    L = []
    kind = 'seq'
    # cycles: one more per extra byte read / written by a 16-bit register
    extra = 0
    if mn in ACC_OPS and mode != 'acc' and wm:
        extra = 2 if mn in SHIFTS or mn in ('TSB', 'TRB') else 1
    if mn in IDX_OPS and wx:
        extra = 1
    if mn in ('PHA', 'PLA') and wm or mn in ('PHX', 'PHY', 'PLX', 'PLY') and wx:
        extra = 1
    L.append('CYC(%d);' % (cyc + extra))

    if mn in BRANCH or mn in ('BRA', 'BRL'):
        tgt = c.o16  # caller passes the resolved target in o16
        if mn in ('BRA', 'BRL'):
            L.append('C.pc = %s; return;' % tgt)
            return L, 'end', m, x
        L.append('if (%s) { CYC(1); C.pc = %s; return; }' % (BRANCH[mn], tgt))
        return L, 'branch', m, x
    if mn == 'JMP':
        if mode == 'abs':
            L.append('C.pc = %s; return;' % c.o16)
        elif mode == 'absi':
            L.append('C.pc = RD16B0(%s); return;' % c.o16)
        else:  # (abs,X): pointer in the code bank
            L.append('{ uint16_t p_ = (uint16_t)(%s + C.x); uint32_t b_ = (uint32_t)%s << 16; '
                     'C.pc = (uint16_t)(RD(b_ | p_) | RD(b_ | (uint16_t)(p_ + 1)) << 8); } return;' % (c.o16, c.pb))
        return L, 'end', m, x
    if mn == 'JML':
        if mode == 'absl':
            L.append('C.pb = (uint8_t)(%s >> 16); C.pc = (uint16_t)%s; return;' % (c.o24, c.o24))
        else:
            L.append('{ uint32_t t_ = RD24B0(%s); C.pc = (uint16_t)t_; C.pb = (uint8_t)(t_ >> 16); } return;' % c.o16)
        return L, 'end', m, x
    if mn == 'JSR':
        ret = hexs((int(c.pc, 16) + 2) & 0xffff) if c.const else '(uint16_t)(%s + 2)' % c.pc
        if mode == 'abs':
            L.append('PUSH16(%s); C.pc = %s; return;' % (ret, c.o16))
        else:
            L.append('{ uint16_t p_ = (uint16_t)(%s + C.x); uint32_t b_ = (uint32_t)%s << 16; '
                     'uint16_t t_ = (uint16_t)(RD(b_ | p_) | RD(b_ | (uint16_t)(p_ + 1)) << 8); PUSH16(%s); C.pc = t_; } return;'
                     % (c.o16, c.pb, ret))
        return L, 'end', m, x
    if mn == 'JSL':
        ret = hexs((int(c.pc, 16) + 3) & 0xffff) if c.const else '(uint16_t)(%s + 3)' % c.pc
        L.append('PUSH8(%s); PUSH16(%s); C.pb = (uint8_t)(%s >> 16); C.pc = (uint16_t)%s; return;' % (c.pb, ret, c.o24, c.o24))
        return L, 'end', m, x
    if mn == 'RTS':
        L.append('C.pc = (uint16_t)(PULL16() + 1); return;')
        return L, 'end', m, x
    if mn == 'RTL':
        L.append('{ uint16_t t_ = PULL16(); C.pb = PULL8(); C.pc = (uint16_t)(t_ + 1); } return;')
        return L, 'end', m, x
    if mn == 'RTI':
        L.append('SETP(PULL8()); C.pc = PULL16(); if (!C.e) C.pb = PULL8(); return;')
        return L, 'end', m, x
    if mn in ('BRK', 'COP'):
        ret = hexs((int(c.pc, 16) + 2) & 0xffff) if c.const else '(uint16_t)(%s + 2)' % c.pc
        L.append('C.pc = %s; cpu_swint(%d); return;' % (ret, 1 if mn == 'BRK' else 0))
        return L, 'end', m, x
    if mn == 'WAI':
        L.append('g_wai = 1; C.pc = %s; return;' % c.npc)
        return L, 'end', m, x
    if mn == 'STP':
        L.append('g_stp = 1; C.pc = %s; return;' % c.pc)
        return L, 'end', m, x
    if mn in ('NOP', 'WDM'):
        return L, kind, m, x
    if mn in ('REP', 'SEP'):
        if mn == 'REP':
            L.append('SETP((uint8_t)(GETP() & ~%s));' % c.o8)
        else:
            L.append('SETP((uint8_t)(GETP() | %s));' % c.o8)
        if c.const:
            v = int(c.o8, 16)
            e = c.e == '1'
            if mn == 'REP':
                if not e:
                    m = 0 if v & 0x20 else m
                    x = 0 if v & 0x10 else x
                return L, 'endw' if v & 0x04 else 'seq', m, x
            m = 1 if v & 0x20 else m
            x = 1 if v & 0x10 else x
            return L, 'seq', m, x
        return L, 'endf', m, x
    if mn == 'MVN' or mn == 'MVP':
        # operand bytes: destination bank, source bank
        L.append('BLOCKMOVE((uint8_t)%s, (uint8_t)(%s >> 8), %d); C.pc = %s; return;'
                 % (c.o16, c.o16, 1 if mn == 'MVN' else -1, c.npc))
        return L, 'end', m, x
    if mn == 'PEA':
        L.append('PUSH16(%s);' % c.o16)
        return L, kind, m, x
    if mn == 'PEI':
        L.append('PUSH16(RD16B0((uint16_t)(C.d + %s)));' % c.o8)
        return L, kind, m, x
    if mn == 'PER':
        L.append('PUSH16((uint16_t)(%s + %s));' % (c.npc, c.o16))
        return L, kind, m, x

    if mode == 'imp':
        S = {
            'CLC': 'C.c = 0;', 'SEC': 'C.c = 1;', 'CLI': 'C.i = 0;', 'SEI': 'C.i = 1;', 'CLV': 'C.v = 0;',
            'CLD': 'C.df = 0;', 'SED': 'C.df = 1;',
            'TSC': 'C.a = C.s; ZN16(C.a);', 'TCD': 'C.d = C.a; ZN16(C.d);', 'TDC': 'C.a = C.d; ZN16(C.a);',
            'TCS': 'C.s = C.e ? (uint16_t)(0x100 | (uint8_t)C.a) : C.a;',
            'TXS': 'C.s = C.e ? (uint16_t)(0x100 | (uint8_t)C.x) : C.x;',
            'XBA': 'C.a = (uint16_t)((C.a >> 8) | (C.a << 8)); ZN8((uint8_t)C.a);',
            'PHB': 'PUSH8(C.db);', 'PLB': 'C.db = PULL8(); ZN8(C.db);',
            'PHD': 'PUSH16(C.d);', 'PLD': 'C.d = PULL16(); ZN16(C.d);',
            'PHK': 'PUSH8(%s);' % c.pb, 'PHP': 'PUSH8(GETP());',
        }
        if mn in S:
            L.append(S[mn])
            return L, 'endw' if mn == 'CLI' else kind, m, x
        if mn == 'PLP':
            L.append('SETP(PULL8());')
            return L, 'endf', m, x
        if mn == 'XCE':
            L.append('{ uint8_t t_ = C.c; C.c = C.e; C.e = t_; if (C.e) { C.m = C.xf = 1; C.x &= 0xFF; C.y &= 0xFF; '
                     'C.s = (uint16_t)(0x100 | (uint8_t)C.s); } }')
            return L, 'endf', m, x
        if mn in ('INX', 'INY', 'DEX', 'DEY'):
            r = 'C.' + mn[2].lower()
            d = '+ 1' if mn[0] == 'I' else '- 1'
            if x:
                L.append('%s = (uint8_t)(%s %s); ZN8((uint8_t)%s);' % (r, r, d, r))
            else:
                L.append('%s = (uint16_t)(%s %s); ZN16(%s);' % (r, r, d, r))
            return L, kind, m, x
        if mn in ('TAX', 'TAY', 'TSX', 'TXY', 'TYX'):
            src = {'TAX': 'C.a', 'TAY': 'C.a', 'TSX': 'C.s', 'TXY': 'C.x', 'TYX': 'C.y'}[mn]
            dst = {'TAX': 'C.x', 'TAY': 'C.y', 'TSX': 'C.x', 'TXY': 'C.y', 'TYX': 'C.x'}[mn]
            if x:
                L.append('%s = (uint8_t)%s; ZN8((uint8_t)%s);' % (dst, src, dst))
            else:
                L.append('%s = %s; ZN16(%s);' % (dst, src, dst))
            return L, kind, m, x
        if mn in ('TXA', 'TYA'):
            src = 'C.x' if mn == 'TXA' else 'C.y'
            if m:
                L.append('C.a = (C.a & 0xFF00) | (uint8_t)%s; ZN8((uint8_t)C.a);' % src)
            else:
                L.append('C.a = %s; ZN16(C.a);' % src)
            return L, kind, m, x
        if mn == 'PHA':
            L.append('PUSH16(C.a);' if wm else 'PUSH8((uint8_t)C.a);')
            return L, kind, m, x
        if mn == 'PLA':
            L.append('C.a = PULL16(); ZN16(C.a);' if wm else '{ uint8_t t_ = PULL8(); C.a = (C.a & 0xFF00) | t_; ZN8(t_); }')
            return L, kind, m, x
        if mn in ('PHX', 'PHY'):
            r = 'C.' + mn[2].lower()
            L.append('PUSH16(%s);' % r if wx else 'PUSH8((uint8_t)%s);' % r)
            return L, kind, m, x
        if mn in ('PLX', 'PLY'):
            r = 'C.' + mn[2].lower()
            L.append('%s = PULL16(); ZN16(%s);' % (r, r) if wx else '%s = PULL8(); ZN8((uint8_t)%s);' % (r, r))
            return L, kind, m, x
        raise ValueError('unhandled implied %s' % mn)

    if mode == 'acc':
        if wm:
            L.append('C.a = %s16(C.a);' % mn)
        else:
            L.append('C.a = (C.a & 0xFF00) | %s8((uint8_t)C.a);' % mn)
        return L, kind, m, x

    if mode in ('imm_m', 'imm_x'):
        w16 = wm if mode == 'imm_m' else wx
        M = c.o16 if w16 else c.o8
        if mn == 'BIT':
            L.append('C.z = (%s & %s) == 0;' % ('C.a' if w16 else '(uint8_t)C.a', M))
        elif mn in ('LDX', 'LDY'):
            r = 'C.' + IDXREG[mn]
            L.append('%s = %s; %s;' % (r, M, 'ZN16(%s)' % r if w16 else 'ZN8((uint8_t)%s)' % r))
        elif mn in ('CPX', 'CPY'):
            r = 'C.' + IDXREG[mn]
            L.append('CMP%s(%s, %s);' % ('16' if w16 else '8', r if w16 else '(uint8_t)%s' % r, M))
        else:
            L.append(alu(mn, M, w16))
        return L, kind, m, x

    # memory operand
    stmt, b0 = ea_of(mode, c)
    L.append(stmt)
    if mn in IDX_OPS:
        r = 'C.' + IDXREG[mn]
        if mn[:2] == 'LD':
            L.append('%s = %s; %s;' % (r, rd(wx, b0), 'ZN16(%s)' % r if wx else 'ZN8((uint8_t)%s)' % r))
        elif mn[:2] == 'ST':
            L.append(wr(wx, b0, r if wx else '(uint8_t)%s' % r))
        else:
            L.append('CMP%s(%s, %s);' % ('16' if wx else '8', r if wx else '(uint8_t)%s' % r, rd(wx, b0)))
        return L, kind, m, x
    if mn == 'STA':
        L.append(wr(wm, b0, 'C.a' if wm else '(uint8_t)C.a'))
        return L, kind, m, x
    if mn == 'STZ':
        L.append(wr(wm, b0, '0'))
        return L, kind, m, x
    if mn in SHIFTS:
        if wm:
            L.append('{ uint16_t t_ = %s; t_ = %s16(t_); %s }' % (rd(True, b0), mn, wr(True, b0, 't_')))
        else:
            L.append('{ uint8_t t_ = RD(ea); t_ = %s8(t_); WR(ea, t_); }' % mn)
        return L, kind, m, x
    if mn in ('TSB', 'TRB'):
        if wm:
            L.append('{ uint16_t t_ = %s; C.z = (t_ & C.a) == 0; %s }'
                     % (rd(True, b0), wr(True, b0, '(uint16_t)(t_ %s)' % ('| C.a' if mn == 'TSB' else '& ~C.a'))))
        else:
            L.append('{ uint8_t t_ = RD(ea); C.z = (t_ & (uint8_t)C.a) == 0; WR(ea, (uint8_t)(t_ %s)); }'
                     % ('| (uint8_t)C.a' if mn == 'TSB' else '& ~(uint8_t)C.a'))
        return L, kind, m, x
    L.append(alu(mn, rd(wm, b0), wm))
    return L, kind, m, x


# ------------------------------------------------------------------ ROM / tracing
class Rom:
    def __init__(self, data):
        if len(data) % 0x8000 == 512:
            data = data[512:]  # copier header
        self.data = data
        self.sha1 = hashlib.sha1(data).hexdigest()
        h = data[0x7fc0:0x7fe0]
        if (h[0x15] & 0x0f) not in (0, 2) and len(data) >= 0x10000:
            sys.exit('expected a LoROM game (map mode %02X)' % h[0x15])
        self.title = bytes(h[:21]).decode('ascii', 'replace').strip()

    def off(self, bank, addr):
        """ROM offset of bank:addr, or None if that is not ROM (LoROM)"""
        if addr < 0x8000 or bank in (0x7e, 0x7f):
            return None
        return ((bank & 0x7f) * 0x8000 + (addr - 0x8000)) % len(self.data)

    def get(self, bank, addr):
        o = self.off(bank, addr & 0xffff)
        return 0 if o is None else self.data[o]

    def word(self, bank, addr):
        return self.get(bank, addr) | self.get(bank, (addr + 1) & 0xffff) << 8


class Block:
    def __init__(self, key):
        self.key = key  # (bank, pc, m, x, e)
        self.insns = []  # (pc, op, operand, len, m, x)
        self.succ = []


def is_code(rom, bank, pc):
    return rom.off(bank, pc) is not None


def trace_block(rom, key):
    bank, pc, m, x, e = key
    b = Block(key)
    p = pc
    while len(b.insns) < MAX_INSNS:
        if not is_code(rom, bank, p):
            break
        op = rom.get(bank, p)
        mn, mode, _ = OPS[op]
        if mn in ('STP', 'WDM') or (mn in ('BRK', 'COP') and not b.insns):
            break  # most likely data, not code: leave it to the interpreter
        n = op_len(op, m, x)
        if p + n > 0x10000:
            break  # wraps around the bank: leave it to the interpreter
        v = 0
        for i in range(1, n):
            v |= rom.get(bank, p + i) << (8 * (i - 1))
        b.insns.append((p, op, v, n, m, x))
        nxt = (p + n) & 0xffff
        if mn in BRANCH or mn in ('BRA', 'BRL'):
            rel = (v - 256 if v >= 128 else v) if mode == 'rel' else (v - 65536 if v >= 32768 else v)
            b.succ.append((bank, (nxt + rel) & 0xffff, m, x, e))
            if mn in ('BRA', 'BRL'):
                break
        elif mn == 'JMP' and mode == 'abs':
            b.succ.append((bank, v, m, x, e))
            break
        elif mn == 'JML' and mode == 'absl':
            b.succ.append((v >> 16, v & 0xffff, m, x, e))
            break
        elif mn == 'JSR' and mode == 'abs':
            b.succ.append((bank, v, m, x, e))
            b.succ.append((bank, nxt, m, x, e))
            break
        elif mn == 'JSL':
            b.succ.append((v >> 16, v & 0xffff, m, x, e))
            b.succ.append((bank, nxt, m, x, e))
            break
        elif mode == 'absix':  # JMP / JSR (table,X): follow the table
            for i in range(MAX_TABLE):
                t = rom.word(bank, (v + 2 * i) & 0xffff)
                if t < 0x8000 or not is_code(rom, bank, t):
                    break
                b.succ.append((bank, t, m, x, e))
            if mn == 'JSR':
                b.succ.append((bank, nxt, m, x, e))
            break
        elif mn in ('JMP', 'JML', 'RTS', 'RTL', 'RTI', 'BRK', 'COP', 'WAI', 'MVN', 'MVP'):
            if mn in ('WAI', 'MVN', 'MVP'):
                b.succ.append((bank, nxt, m, x, e))
            break
        c = Ctx(hexs(v & 0xff, 2), hexs(v & 0xffff), hexs(v, 6), hexs(p), hexs(nxt), hexs(bank, 2), str(e), True)
        _, kind, m2, x2 = emit(op, c, m, x)
        if kind in ('endw', 'endf'):
            if kind == 'endw':
                b.succ.append((bank, nxt, m2, x2, e))
            elif mn == 'PLP':  # usually restores the flags of a PHP earlier: guess them all
                for mm in (0, 1):
                    for xx in (0, 1):
                        b.succ.append((bank, nxt, mm, xx, e))
            elif mn == 'XCE':  # CLC; XCE = native mode (flags unchanged), SEC; XCE = emulation mode
                b.succ.append((bank, nxt, m, x, 0))
                b.succ.append((bank, nxt, 1, 1, 1))
            break
        m, x = m2, x2
        p = nxt
    return b


def flags_id(m, x, e):
    return m | x << 1 | e << 2


def block_name(prefix, key):
    bank, pc, m, x, e = key
    return '%s_B_%02X%04X_%d' % (prefix, bank, pc, flags_id(m, x, e))


def table_key(key):
    bank, pc, m, x, e = key
    return bank << 16 | pc | m << 24 | x << 25 | e << 26


# ------------------------------------------------------------------ code generation
# game hooks: prefix -> {(bank, pc): C call made before that instruction runs}. A ('jump', call)
# hook returns a new PC (>= 0) to continue at instead, or -1 to run the code as it is.
HOOKS = {
    # Desert Strike, widescreen: the sprite-piece writers hide every piece at screen x >= 256
    # (CMP #$0100 after the piece's x is worked out); in the extended view, pieces up to the right
    # edge take the game's own path for x < 0 instead, which stores x as 9 bits (see lookahead.c)
    'ds': {
        (0x01, 0xC40A): ('jump', 'ws_ds_sprite_x(0xC41B)'),
        (0x01, 0xC4A0): ('jump', 'ws_ds_sprite_x(0xC4B9)'),
        (0x01, 0xC5F1): ('jump', 'ws_ds_sprite_x(0xC602)'),
        (0x01, 0xC687): ('jump', 'ws_ds_sprite_x(0xC6A0)'),
    },
    # Jungle Strike, widescreen: after each redraw of BG1 (buildings, trees, fences), the same is
    # drawn for the side areas (see lookahead.c)
    'js': {
        (0x80, 0x83FF): 'ws_js_strip_built()',
    },
    # Urban Strike: the vblank handler (80:D623-DEDC) gets the CPU time it needs; widescreen: the map window moves on before the wider picture would leave it
    # (see lookahead.c)
    'us': {
        (0xB2, 0xA369): 'ws_us_start()',
        (0x80, 0xD636): 'us_nmi_begin()',
        (0x80, 0xDEDC): 'us_nmi_end()',
        (0xB2, 0x97E5): 'ws_us_window()',
        (0xB2, 0xA7DB): 'ws_us_step(-8)',
        (0xB2, 0xA7FD): 'ws_us_step(8)',
    },
}
GAME_INDEX = {'ds': 0, 'js': 1, 'us': 2}


def hook_code(h):
    if isinstance(h, tuple):
        return '{ int np_ = %s; if (np_ >= 0) { C.pc = (uint16_t)np_; return; } }' % h[1]
    return '%s;' % h


def gen_block(rom, b, prefix):
    name = block_name(prefix, b.key)
    bank, _, _, _, e = b.key
    out = ['static void %s(void) {' % name, '  uint32_t ea; (void)ea;']
    starts = {p: i for i, (p, _, _, _, _, _) in enumerate(b.insns)}
    flags_at = {p: (mm, xx) for (p, _, _, _, mm, xx) in b.insns}
    # branches back into this block (same flags) become gotos: tight loops stay inside the block
    labels = set()
    body = []
    n = len(b.insns)
    for i, (p, op, v, ln, m, x) in enumerate(b.insns):
        mn, mode, _ = OPS[op]
        nxt = (p + ln) & 0xffff
        o16 = v & 0xffff
        if mn in BRANCH or mn in ('BRA', 'BRL'):
            rel = (v - 256 if v >= 128 else v) if mode == 'rel' else (v - 65536 if v >= 32768 else v)
            o16 = (nxt + rel) & 0xffff
        if mn == 'PER':
            o16 = v - 65536 if v >= 32768 else v
        c = Ctx(hexs(v & 0xff, 2), hexs(o16) if mn != 'PER' else str(o16), hexs(v, 6), hexs(p), hexs(nxt), hexs(bank, 2), str(e), True)
        lines, kind, _, _ = emit(op, c, m, x)
        t, _ = dis(lambda a: rom.get(bank, a), p, m, x)
        body.append('  /* %02X:%04X %s */' % (bank, p, t.replace('*/', '* /')))
        if (bank, p) in HOOKS.get(prefix, {}):
            body.append('  ' + hook_code(HOOKS[prefix][(bank, p)]))
        local = (mn in BRANCH or mn in ('BRA', 'BRL')) and o16 in starts and flags_at[o16] == (m, x)
        for l in lines:
            if local and ('C.pc = %s; return;' % hexs(o16)) in l:
                labels.add(o16)
                l = l.replace('C.pc = %s; return;' % hexs(o16),
                              'if (EVT()) { C.pc = %s; return; } goto L_%04X;' % (hexs(o16), o16))
            body.append('  ' + l)
        last = i == n - 1
        if kind == 'end':
            break
        if last or kind in ('endw', 'endf'):
            body.append('  C.pc = %s; return;' % hexs(nxt))
            break
        body.append('  if (EVT()) { C.pc = %s; return; }' % hexs(nxt))
    # place labels
    final = []
    for l in body:
        s = l.strip()
        if s.startswith('/* ') and len(s) > 11 and s[3:5] == '%02X' % bank and s[5] == ':':
            pc = int(s[6:10], 16)
            if pc in labels:
                final.append('L_%04X:;' % pc)
        final.append(l)
    out += final
    out.append('}')
    return name, '\n'.join(out)


def gen_interp():
    """the fallback interpreter: one case per opcode and M / X combination, from the same templates"""
    out = ['// Generated by tools/recomp.py: 65816 interpreter (fallback for code not recompiled).',
           '#include "cpu_rt.h"', '',
           'void interp_step(void) {',
           '  uint16_t pc0 = C.pc, npc; uint32_t ea; (void)ea;',
           '  uint32_t pbk = (uint32_t)C.pb << 16;']
    for g in sorted(HOOKS):
        for (bk, pc), call in sorted(HOOKS[g].items()):
            out.append('  if (pc0 == 0x%04X && C.pb == 0x%02X && g_curGame == %d) %s' % (pc, bk, GAME_INDEX[g], hook_code(call)))
    out += ['  uint8_t op = RD(pbk | pc0);',
            '  uint8_t o8 = RD(pbk | (uint16_t)(pc0 + 1));',
            '  uint16_t o16 = (uint16_t)(o8 | RD(pbk | (uint16_t)(pc0 + 2)) << 8);',
            '  uint32_t o24 = 0; (void)o24;',
            '  switch (op | (C.m ? 0x100 : 0) | (C.xf ? 0x200 : 0)) {']
    for mx in range(4):
        m, x = mx & 1, mx >> 1
        for op in range(256):
            mn, mode, _ = OPS[op]
            n = op_len(op, m, x)
            out.append('  case 0x%03X: {  /* %s %s m%d x%d */' % (op | m << 8 | x << 9, mn, mode, m, x))
            out.append('    npc = (uint16_t)(pc0 + %d); C.pc = npc;' % n)
            if n == 4:
                out.append('    o24 = o16 | (uint32_t)RD(pbk | (uint16_t)(pc0 + 3)) << 16;')
            o16 = 'o16'
            if mn in BRANCH or mn == 'BRA':
                out.append('    o16 = (uint16_t)(npc + (int8_t)o8);')
            elif mn == 'BRL':
                out.append('    o16 = (uint16_t)(npc + (int16_t)o16);')
            elif mn == 'PER':
                o16 = '(int16_t)o16'
            c = Ctx('o8', o16, 'o24', 'pc0', 'npc', 'C.pb', 'C.e', False)
            lines, kind, _, _ = emit(op, c, m, x)
            for l in lines:
                out.append('    ' + l)
            out.append('    return;')
            out.append('  }')
    out += ['  }', '}', '']
    return '\n'.join(out)


def native_vectors(rom):
    """(address, emulation mode) of the reset, NMI and IRQ handlers"""
    v = []
    base = 0x7fe0
    w = lambda o: rom.data[base + o] | rom.data[base + o + 1] << 8
    v.append((w(0x1c), 1))   # reset (emulation mode)
    v.append((w(0x0a), 0))   # native NMI
    v.append((w(0x0e), 0))   # native IRQ
    v.append((w(0x1a), 1))   # emulation NMI
    v.append((w(0x1e), 1))   # emulation IRQ / BRK
    return v


def write_stub(out, P):
    os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        if f.startswith(P + '_gen_') and f.endswith('.c'):
            os.remove(os.path.join(out, f))
    with open(os.path.join(out, P + '_table.c'), 'w') as f:
        f.write('// Generated by tools/recomp.py: this game was built without its ROM.\n#include "cpu_rt.h"\n'
                'const RecompEntry %s_recomp_table[] = {{0, 0}};\nconst int %s_recomp_count = 0;\n'
                'const char %s_recomp_rom_sha1[] = "";\n' % (P, P, P))
    with open(os.path.join(out, 'interp.c'), 'w') as f:
        f.write(gen_interp())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rom')
    ap.add_argument('out')
    ap.add_argument('--entries', action='append', default=[])
    ap.add_argument('--save-entries')
    ap.add_argument('--prefix', default='ds')
    ap.add_argument('--blocks-per-file', type=int, default=1500)
    ap.add_argument('--dis', help='disassemble BANK:ADDR[:N[:MX]] (MX = 0..3, bit 0 M, bit 1 X)')
    ap.add_argument('--stub', action='store_true', help='no ROM for this game: write an empty table')
    a = ap.parse_args()
    P = a.prefix
    if a.stub:
        write_stub(a.out, P)
        print(P + ': no ROM, empty table')
        return
    rom = Rom(open(a.rom, 'rb').read())
    if a.dis:
        parts = a.dis.split(':')
        bank, pc = int(parts[0], 16), int(parts[1], 16)
        cnt = int(parts[2]) if len(parts) > 2 else 40
        mx = int(parts[3]) if len(parts) > 3 else 3
        m, x = mx & 1, mx >> 1
        for _ in range(cnt):
            t, l = dis(lambda q: rom.get(bank, q), pc, m, x)
            print('%02X:%04X  %s' % (bank, pc, t))
            op = rom.get(bank, pc)
            if OPS[op][0] == 'REP':
                v = rom.get(bank, pc + 1)
                m = 0 if v & 0x20 else m
                x = 0 if v & 0x10 else x
            elif OPS[op][0] == 'SEP':
                v = rom.get(bank, pc + 1)
                m = 1 if v & 0x20 else m
                x = 1 if v & 0x10 else x
            pc = (pc + l) & 0xffff
        return

    work, seen, entries = [], set(), set()

    def push(key):
        bank, pc, m, x, e = key
        if e:
            m = x = 1
        key = (bank, pc, m, x, e)
        if not is_code(rom, bank, pc) or key in seen:
            return
        seen.add(key)
        work.append(key)

    for addr, emu in native_vectors(rom):
        if emu:
            push((0, addr, 1, 1, 1))
        else:
            for mx in range(4):
                push((0, addr, mx & 1, mx >> 1, 0))
    for path in a.entries:
        if not os.path.exists(path):
            continue
        for line in open(path):
            parts = line.split()
            if not parts:
                continue
            try:
                k = int(parts[0], 16)
            except ValueError:
                continue
            key = ((k >> 16) & 0xff, k & 0xffff, (k >> 24) & 1, (k >> 25) & 1, (k >> 26) & 1)
            entries.add(key)
            push(key)

    blocks = {}
    while work:
        key = work.pop()
        b = trace_block(rom, key)
        if not b.insns:
            continue
        blocks[key] = b
        for s in b.succ:
            push(s)

    os.makedirs(a.out, exist_ok=True)
    for f in os.listdir(a.out):
        if f.startswith(P + '_gen_') and f.endswith('.c'):
            os.remove(os.path.join(a.out, f))
    keys = sorted(blocks)
    names = []
    hdr = '// Generated by tools/recomp.py from your ROM - do not distribute.\n#include "cpu_rt.h"\n\n'
    for fi in range(0, len(keys), a.blocks_per_file):
        chunk = keys[fi:fi + a.blocks_per_file]
        body, pubs = [], []
        for k in chunk:
            nm, code = gen_block(rom, blocks[k], P)
            names.append((k, nm))
            body.append(code)
            pubs.append('void %s_pub(void) { %s(); }' % (nm, nm))
        with open(os.path.join(a.out, '%s_gen_%03d.c' % (P, fi // a.blocks_per_file)), 'w') as f:
            f.write(hdr + '\n\n'.join(body) + '\n\n' + '\n'.join(pubs) + '\n')
    with open(os.path.join(a.out, P + '_table.c'), 'w') as f:
        f.write(hdr)
        for (_, nm) in names:
            f.write('void %s_pub(void);\n' % nm)
        f.write('\nconst RecompEntry %s_recomp_table[] = {\n' % P)
        for (k, nm) in names:
            f.write('  {0x%08X, %s_pub},\n' % (table_key(k), nm))
        f.write('};\nconst int %s_recomp_count = %d;\n' % (P, len(names)))
        f.write('const char %s_recomp_rom_sha1[] = "%s";\n' % (P, rom.sha1))
    with open(os.path.join(a.out, 'interp.c'), 'w') as f:
        f.write(gen_interp())
    if a.save_entries:
        os.makedirs(os.path.dirname(os.path.abspath(a.save_entries)), exist_ok=True)
        with open(a.save_entries, 'w') as f:
            for k in sorted(entries):
                f.write('%08X\n' % table_key(k))
    ninsn = sum(len(b.insns) for b in blocks.values())
    print('%s: %s - recompiled %d blocks (%d instructions), %d logged entries'
          % (P, rom.title, len(blocks), ninsn, len(entries)))


if __name__ == '__main__':
    main()
