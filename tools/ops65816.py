"""65816 opcode table for the recompiler: OPS[op] = (mnemonic, addressing mode, base cycles).
Base cycles are for 8-bit registers with the direct page register's low byte at 0; the recompiler
adds one cycle per extra byte when a register is 16 bits wide."""

# operand bytes per mode; 'imm_m' / 'imm_x' depend on the M / X flag (1 or 2 bytes)
MODE_LEN = {
    'imp': 0, 'acc': 0, 'imm8': 1, 'imm_m': None, 'imm_x': None, 'imm16': 2,
    'dp': 1, 'dpx': 1, 'dpy': 1, 'dpi': 1, 'dpix': 1, 'dpiy': 1, 'dpil': 1, 'dpily': 1,
    'abs': 2, 'absx': 2, 'absy': 2, 'absl': 3, 'abslx': 3, 'sr': 1, 'sriy': 1,
    'rel': 1, 'rel16': 2, 'absi': 2, 'absix': 2, 'absil': 2, 'move': 2,
}

_T = """
00 BRK imm8 7|01 ORA dpix 6|02 COP imm8 7|03 ORA sr 4|04 TSB dp 5|05 ORA dp 3|06 ASL dp 5|07 ORA dpil 6
08 PHP imp 3|09 ORA imm_m 2|0A ASL acc 2|0B PHD imp 4|0C TSB abs 6|0D ORA abs 4|0E ASL abs 6|0F ORA absl 5
10 BPL rel 2|11 ORA dpiy 5|12 ORA dpi 5|13 ORA sriy 7|14 TRB dp 5|15 ORA dpx 4|16 ASL dpx 6|17 ORA dpily 6
18 CLC imp 2|19 ORA absy 4|1A INC acc 2|1B TCS imp 2|1C TRB abs 6|1D ORA absx 4|1E ASL absx 7|1F ORA abslx 5
20 JSR abs 6|21 AND dpix 6|22 JSL absl 8|23 AND sr 4|24 BIT dp 3|25 AND dp 3|26 ROL dp 5|27 AND dpil 6
28 PLP imp 4|29 AND imm_m 2|2A ROL acc 2|2B PLD imp 5|2C BIT abs 4|2D AND abs 4|2E ROL abs 6|2F AND absl 5
30 BMI rel 2|31 AND dpiy 5|32 AND dpi 5|33 AND sriy 7|34 BIT dpx 4|35 AND dpx 4|36 ROL dpx 6|37 AND dpily 6
38 SEC imp 2|39 AND absy 4|3A DEC acc 2|3B TSC imp 2|3C BIT absx 4|3D AND absx 4|3E ROL absx 7|3F AND abslx 5
40 RTI imp 7|41 EOR dpix 6|42 WDM imm8 2|43 EOR sr 4|44 MVP move 7|45 EOR dp 3|46 LSR dp 5|47 EOR dpil 6
48 PHA imp 3|49 EOR imm_m 2|4A LSR acc 2|4B PHK imp 3|4C JMP abs 3|4D EOR abs 4|4E LSR abs 6|4F EOR absl 5
50 BVC rel 2|51 EOR dpiy 5|52 EOR dpi 5|53 EOR sriy 7|54 MVN move 7|55 EOR dpx 4|56 LSR dpx 6|57 EOR dpily 6
58 CLI imp 2|59 EOR absy 4|5A PHY imp 3|5B TCD imp 2|5C JML absl 4|5D EOR absx 4|5E LSR absx 7|5F EOR abslx 5
60 RTS imp 6|61 ADC dpix 6|62 PER rel16 6|63 ADC sr 4|64 STZ dp 3|65 ADC dp 3|66 ROR dp 5|67 ADC dpil 6
68 PLA imp 4|69 ADC imm_m 2|6A ROR acc 2|6B RTL imp 6|6C JMP absi 5|6D ADC abs 4|6E ROR abs 6|6F ADC absl 5
70 BVS rel 2|71 ADC dpiy 5|72 ADC dpi 5|73 ADC sriy 7|74 STZ dpx 4|75 ADC dpx 4|76 ROR dpx 6|77 ADC dpily 6
78 SEI imp 2|79 ADC absy 4|7A PLY imp 4|7B TDC imp 2|7C JMP absix 6|7D ADC absx 4|7E ROR absx 7|7F ADC abslx 5
80 BRA rel 3|81 STA dpix 6|82 BRL rel16 4|83 STA sr 4|84 STY dp 3|85 STA dp 3|86 STX dp 3|87 STA dpil 6
88 DEY imp 2|89 BIT imm_m 2|8A TXA imp 2|8B PHB imp 3|8C STY abs 4|8D STA abs 4|8E STX abs 4|8F STA absl 5
90 BCC rel 2|91 STA dpiy 6|92 STA dpi 5|93 STA sriy 7|94 STY dpx 4|95 STA dpx 4|96 STX dpy 4|97 STA dpily 6
98 TYA imp 2|99 STA absy 5|9A TXS imp 2|9B TXY imp 2|9C STZ abs 4|9D STA absx 5|9E STZ absx 5|9F STA abslx 5
A0 LDY imm_x 2|A1 LDA dpix 6|A2 LDX imm_x 2|A3 LDA sr 4|A4 LDY dp 3|A5 LDA dp 3|A6 LDX dp 3|A7 LDA dpil 6
A8 TAY imp 2|A9 LDA imm_m 2|AA TAX imp 2|AB PLB imp 4|AC LDY abs 4|AD LDA abs 4|AE LDX abs 4|AF LDA absl 5
B0 BCS rel 2|B1 LDA dpiy 5|B2 LDA dpi 5|B3 LDA sriy 7|B4 LDY dpx 4|B5 LDA dpx 4|B6 LDX dpy 4|B7 LDA dpily 6
B8 CLV imp 2|B9 LDA absy 4|BA TSX imp 2|BB TYX imp 2|BC LDY absx 4|BD LDA absx 4|BE LDX absy 4|BF LDA abslx 5
C0 CPY imm_x 2|C1 CMP dpix 6|C2 REP imm8 3|C3 CMP sr 4|C4 CPY dp 3|C5 CMP dp 3|C6 DEC dp 5|C7 CMP dpil 6
C8 INY imp 2|C9 CMP imm_m 2|CA DEX imp 2|CB WAI imp 3|CC CPY abs 4|CD CMP abs 4|CE DEC abs 6|CF CMP absl 5
D0 BNE rel 2|D1 CMP dpiy 5|D2 CMP dpi 5|D3 CMP sriy 7|D4 PEI dp 6|D5 CMP dpx 4|D6 DEC dpx 6|D7 CMP dpily 6
D8 CLD imp 2|D9 CMP absy 4|DA PHX imp 3|DB STP imp 3|DC JML absil 6|DD CMP absx 4|DE DEC absx 7|DF CMP abslx 5
E0 CPX imm_x 2|E1 SBC dpix 6|E2 SEP imm8 3|E3 SBC sr 4|E4 CPX dp 3|E5 SBC dp 3|E6 INC dp 5|E7 SBC dpil 6
E8 INX imp 2|E9 SBC imm_m 2|EA NOP imp 2|EB XBA imp 3|EC CPX abs 4|ED SBC abs 4|EE INC abs 6|EF SBC absl 5
F0 BEQ rel 2|F1 SBC dpiy 5|F2 SBC dpi 5|F3 SBC sriy 7|F4 PEA imm16 5|F5 SBC dpx 4|F6 INC dpx 6|F7 SBC dpily 6
F8 SED imp 2|F9 SBC absy 4|FA PLX imp 4|FB XCE imp 2|FC JSR absix 8|FD SBC absx 4|FE INC absx 7|FF SBC abslx 5
"""

OPS = {}
for _cell in _T.replace('\n', '|').split('|'):
    _p = _cell.split()
    if _p:
        OPS[int(_p[0], 16)] = (_p[1], _p[2], int(_p[3]))
assert len(OPS) == 256


def op_len(op, m, x):
    """total instruction length in bytes"""
    mode = OPS[op][1]
    if mode == 'imm_m':
        return 2 if m else 3
    if mode == 'imm_x':
        return 2 if x else 3
    return 1 + MODE_LEN[mode]


def dis(get, pc, m, x):
    """text of the instruction at pc (get(addr) reads a byte of the same bank) and its length"""
    op = get(pc)
    mn, mode, _ = OPS[op]
    n = op_len(op, m, x)
    v = 0
    for i in range(1, n):
        v |= get((pc + i) & 0xffff) << (8 * (i - 1))
    f = {
        'imp': '', 'acc': 'A', 'imm8': '#$%02X', 'imm_m': '#$%0*X', 'imm_x': '#$%0*X', 'imm16': '#$%04X',
        'dp': '$%02X', 'dpx': '$%02X,X', 'dpy': '$%02X,Y', 'dpi': '($%02X)', 'dpix': '($%02X,X)',
        'dpiy': '($%02X),Y', 'dpil': '[$%02X]', 'dpily': '[$%02X],Y', 'abs': '$%04X', 'absx': '$%04X,X',
        'absy': '$%04X,Y', 'absl': '$%06X', 'abslx': '$%06X,X', 'sr': '$%02X,S', 'sriy': '($%02X,S),Y',
        'rel': '', 'rel16': '', 'absi': '($%04X)', 'absix': '($%04X,X)', 'absil': '[$%04X]', 'move': '',
    }[mode]
    if mode in ('imm_m', 'imm_x'):
        arg = f % ((n - 1) * 2, v)
    elif mode == 'rel':
        arg = '$%04X' % ((pc + 2 + (v - 256 if v >= 128 else v)) & 0xffff)
    elif mode == 'rel16':
        arg = '$%04X' % ((pc + 3 + (v - 65536 if v >= 32768 else v)) & 0xffff)
    elif mode == 'move':
        arg = '$%02X,$%02X' % (v >> 8, v & 0xff)  # source bank, destination bank
    else:
        arg = f % v if '%' in f else f
    return ('%s %s' % (mn, arg)).strip(), n
