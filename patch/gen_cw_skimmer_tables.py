"""Generate compact C11 lookup/WFST/prior/resampler tables for CW.BIN (CW Skimmer 2.1)."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import math
from pathlib import Path
import sys


CATEGORY_PRIORS = (0.01, 0.3, 0.6, 0.6, 0.3, 0.4)

CALLSIGN_STRUCTURE_WEIGHTS = (
    0.806858,
    0.076643,
    0.002267,
    0.075624,
    0.011884,
    0.000002,
    0.026237,
    0.000485,
    0.000002,
)

CALLSIGN_PREFIX = [
    ("@", 0.199743),
    ("@@", 0.74399),
    ("#@", 0.054979),
    ("#@@", 0.001288),
]

CALLSIGN_DIGIT = [
    ("#", 0.939686),
    ("##", 0.052986),
    ("###", 0.00501),
    ("####", 0.002317),
]

CALLSIGN_SUFFIX = [
    ("@", 0.021387),
    ("@@", 0.392918),
    ("@@@", 0.571806),
    ("@@@@", 0.009582),
    ("@@@@@", 0.002967),
    ("@@@@@@", 0.00134),
]

PORTABLE_PREFIX = [
    ("#@@", 0.002199),
    ("@#@", 0.008175),
    ("@##", 0.014827),
    ("@@#@", 0.018811),
    ("#@", 0.045966),
    ("#@#", 0.054554),
    ("@", 0.055701),
    ("@#", 0.08404),
    ("@@", 0.219683),
    ("@@#", 0.496044),
]

PORTABLE_SUFFIX = [
    ("FJL", 0.000367),
    ("G", 0.00078),
    ("E", 0.001056),
    ("QRPP", 0.001446),
    ("ANT", 0.001675),
    ("T", 0.002891),
    ("J", 0.004314),
    ("LGT", 0.005002),
    ("AM", 0.007022),
    ("A", 0.007),
    ("LH", 0.015627),
    ("MM", 0.049772),
    ("QRP", 0.067441),
    ("M", 0.117189),
    ("#", 0.272562),
    ("P", 0.439088),
]

WORDTYPE_0 = [
    ("+", 0.12),
    ("##", 0.03),
    ("###", 0.1),
    ("*", 0.1672),
    ("**", 0.2569),
    ("***", 0.1939),
    ("****", 0.1745),
    ("*****", 0.0921),
    ("******", 0.025),
    ("*******", 0.008),
    ("********", 0.003),
    ("*********", 0.001),
    ("**********", 0.0001),
    ("***********", 0.0003),
    ("************", 0.0002),
]

WORDTYPE_1 = [
    ("KHZ", 0.012), ("##F", 0.012), ("SNOW", 0.012), ("SHE", 0.012), ("PLUS", 0.012),
    ("##DB", 0.012), ("GOT", 0.012), ("SUM", 0.012), ("FAMILY", 0.012), ("MTRS", 0.012),
    ("FREQ", 0.012), ("AS", 0.012), ("PADDLE", 0.012), ("KEY", 0.012), ("KEYER", 0.012),
    ("INTO", 0.012), ("TOP", 0.012), ("ICOM", 0.012), ("RUNNING", 0.012), ("YOUR", 0.012),
    ("USE", 0.012), ("WHEN", 0.012), ("SEND", 0.012), ("LOT", 0.012), ("GET", 0.012),
    ("STN", 0.012), ("WTS", 0.012), ("#TT", 0.012), ("#OO", 0.012), ("#5O", 0.012),
    ("IOTA", 0.012), ("MUCH", 0.012), ("THAT", 0.012), ("HIS", 0.012), ("EMAIL", 0.012),
    ("THEY", 0.012), ("CANT", 0.012), ("BIG", 0.012), ("GO", 0.012), ("WELL", 0.012),
    ("DIPOLE", 0.012), ("QSLL", 0.012), ("CHAT", 0.012), ("TTL", 0.012), ("VERT", 0.012),
    ("WID", 0.012), ("TRY", 0.012), ("OFF", 0.012), ("G5RV", 0.012), ("GREAT", 0.012),
    ("GUESS", 0.012), ("BY", 0.012), ("OPR", 0.012), ("BT", 0.012), ("ONLY", 0.012),
    ("LOOP", 0.012), ("DAY", 0.012), ("PUT", 0.012), ("NEED", 0.012), ("WORK", 0.012),
    ("BED", 0.012), ("ELE", 0.012), ("QUAD", 0.012), ("YAGI", 0.012), ("USA", 0.012),
    ("BEAM", 0.012), ("RRR", 0.012), ("ARE", 0.012), ("FAR", 0.012), ("THEN", 0.012),
    ("BAND", 0.012), ("SOLID", 0.012), ("LID", 0.012), ("JUST", 0.012), ("BTU", 0.012),
    ("HW", 0.012), ("BAD", 0.012), ("PHONE", 0.012), ("COM", 0.012), ("SAME", 0.012),
    ("NO", 0.012), ("WILL", 0.012), ("SIG", 0.012), ("SIGS", 0.012), ("SURE", 0.012),
    ("QRM", 0.012), ("QRN", 0.012), ("MNI", 0.012), ("HAM", 0.012), ("GUD", 0.012),
    ("AND", 0.012), ("BEEN", 0.012), ("BEST", 0.012), ("BUT", 0.012), ("HW?", 0.012),
    ("THIS", 0.012), ("WHILE", 0.012), ("ABT", 0.0161), ("NEW", 0.0161), ("ON", 0.0061),
    ("YOU", 0.0161), ("IN", 0.0201), ("IS", 0.0201), ("R", 0.0201), ("THE", 0.0201),
    ("U", 0.0201), ("A", 0.0241), ("SO", 0.0241), ("ES", 0.0281), ("SK", 0.0281),
    ("73", 0.0321), ("I", 0.0321), ("AR", 0.0361), ("TO", 0.0442), ("TU", 0.0522),
    ("K", 0.884), ("DX", 0.003), ("PSE", 0.003), ("KN", 0.003), ("BK", 0.003),
    ("TNX", 0.003), ("EE", 0.003), ("GM", 0.003), ("GE", 0.003), ("GA", 0.003),
    ("GN", 0.003), ("DR", 0.003), ("OM", 0.003), ("UR", 0.003), ("URS", 0.003),
    ("RST", 0.003), ("OP", 0.003), ("MY", 0.003), ("NAME", 0.003), ("QTH", 0.003),
    ("HR", 0.003), ("NR", 0.003), ("RIG", 0.003), ("ANT", 0.003), ("QSL", 0.003),
    ("CFM", 0.003), ("GL", 0.003), ("HPE", 0.003), ("CU", 0.003), ("AGN", 0.003),
    ("CUL", 0.003), ("RR", 0.003), ("OK", 0.03), ("HI", 0.003), ("HEE", 0.003),
    ("QSY", 0.003), ("QRT", 0.003), ("FER", 0.003), ("END", 0.003), ("QSO", 0.003),
    ("OF", 0.003), ("IT", 0.003), ("ITS", 0.003), ("HVE", 0.003), ("HAS", 0.003),
    ("HAD", 0.003), ("FB", 0.003), ("CAN", 0.003), ("BE", 3e-05), ("ALL", 0.003),
    ("YES", 0.003), ("XYL", 0.003), ("YEAR", 0.003), ("YRS", 0.003), ("WX", 0.003),
    ("WEAK", 0.003), ("WESR", 0.003), ("WE", 0.003), ("WRK", 0.003), ("WKD", 0.003),
    ("WAS", 0.003), ("VY", 0.003), ("TKS", 0.003), ("SRI", 0.003), ("QRU", 0.003),
    ("QSB", 0.003), ("OUR", 0.003), ("OUT", 0.003), ("OLD", 0.003), ("NOW", 0.003),
    ("NW", 0.003), ("NOT", 0.003), ("NICE", 0.003), ("NEXT", 0.003), ("MUST", 0.003),
    ("MID", 0.003), ("ME", 0.003), ("MAN", 0.003), ("LIKE", 0.003), ("KNOW", 0.003),
    ("HOME", 0.003), ("HALF", 0.003), ("ELSE", 0.003), ("DONE", 0.003), ("DEG", 0.003),
    ("CIAO", 0.003), ("BTR", 0.003), ("BACK", 0.003), ("AT", 0.003), ("ARE", 0.003),
    ("ALSO", 0.003), ("AGE", 0.003), ("CPY", 0.003), ("TEMP", 0.003), ("RPRT", 0.003),
    ("GB", 0.003), ("QRX", 0.003), ("KW", 0.003), ("CW", 0.003), ("SSB", 0.003),
    ("PSK", 0.003), ("RTTY", 0.003), ("QSB", 0.003), ("NW", 0.003), ("QRU", 0.003),
    ("=", 0.26), ("?", 0.3), ("VIA", 0.003), ("BURO", 0.003), ("NA", 0.003),
    ("EU", 0.003), ("CALL", 0.003),
]

WORDTYPE_2 = [
    ("5NN", 0.8), ("HNN", 0.05), ("SNN", 0.05), ("SENN", 0.05), ("ESNN", 0.05),
    ("IINN", 0.05), ("VNN", 0.05), ("FNN", 0.05), ("LNN", 0.05), ("BNN", 0.05),
    ("3#N", 0.05), ("4#N", 0.05), ("5#N", 0.05), ("3#9", 0.05), ("4#9", 0.05),
    ("5#9", 0.05), ("H#N", 0.05),
]

WORDTYPE_3 = [
    ("DE", 0.45), ("SS", 0.05), ("UP", 0.05), ("UP1", 0.05), ("UP2", 0.05),
    ("QRZ", 0.05), ("QRZ?", 0.05), ("FD", 0.05), ("NA", 0.05), ("CQ", 0.05),
    ("TEST", 0.1),
]

WORDTYPE_4 = [("QRL?", 1.0), ("QRL", 1.0)]

MORSE_TABLE = [
    ("1", ".----"),
    ("2", "..---"),
    ("3", "...--"),
    ("4", "....-"),
    ("5", "....."),
    ("6", "-...."),
    ("7", "--..."),
    ("8", "---.."),
    ("9", "----."),
    ("0", "-----"),
    ("A", ".-"),
    ("B", "-..."),
    ("C", "-.-."),
    ("D", "-.."),
    ("E", "."),
    ("F", "..-."),
    ("G", "--."),
    ("H", "...."),
    ("I", ".."),
    ("J", ".---"),
    ("K", "-.-"),
    ("L", ".-.."),
    ("M", "--"),
    ("N", "-."),
    ("O", "---"),
    ("P", ".--."),
    ("Q", "--.-"),
    ("R", ".-."),
    ("S", "..."),
    ("T", "-"),
    ("U", "..-"),
    ("V", "...-"),
    ("W", ".--"),
    ("X", "-..-"),
    ("Y", "-.--"),
    ("Z", "--.."),
    ("/", "-..-."),
    (".", ".-.-.-"),
    (",", "--..--"),
    ("?", "..--.."),
    ("=", "-...-"),
    ("SK", "...-.-"),
    ("AR", ".-.-."),
    ("AS", ".-..."),
    ("KN", "-.--."),
    ("CQ", "-.-.--.-"),
    ("BK", "-...-.-"),
    ("DX", "-..-..-"),
    ("=", "-....-"),
    ("=", "-.....-"),
    ("?", "...--.."),
    ("?", "..--..."),
    ("?", "..--."),
    ("?", ".--.."),
    ("1", ".-----"),
    ("2", "..----"),
    ("2", "...---"),
    ("3", "....--"),
    ("4", ".....-"),
    ("5", "......"),
    ("5", "......."),
    ("6", "-....."),
    ("7", "--...."),
    ("8", "---..."),
]

PRIORS = [0.58, 0.42, 0.65, 0.23, 0.12]
INIT_MU = [1.62, 2.70, 1.50, 2.72, 3.56]
INIT_VAR = [0.0567, 0.0509, 0.0710, 0.2000, 0.2000]
INIT_COV = [
    [0.0567, 0.0492, 0.0454, 0.0474, 0.0367],
    [0.0492, 0.0509, 0.0508, 0.0502, 0.0385],
    [0.0454, 0.0508, 0.0710, 0.0602, 0.0464],
    [0.0474, 0.0502, 0.0602, 0.2000, 0.0612],
    [0.0367, 0.0385, 0.0464, 0.0612, 0.2000],
]
INIT_PREC = [
    [118.207, -135.314, 22.053, -0.504, -0.605],
    [-135.314, 225.803, -72.142, -2.550, -1.120],
    [22.053, -72.142, 55.725, -3.252, -2.092],
    [-0.504, -2.550, -3.252, 6.983, -0.799],
    [-0.605, -1.120, -2.092, -0.799, 6.057],
]
P_SPACE = [
    [0.0, 0.0, 0.0, 0.0, 0.00027, 0.00014, 0.0, 0.0],
    [0.0, 0.0, 0.0, 0.00027, 0.00041, 0.00082, 0.0, 0.0],
    [0.0, 0.00041, 0.00123, 0.00519, 0.00505, 0.00191, 0.0, 0.0],
    [0.00027, 0.00178, 0.01939, 0.04984, 0.01065, 0.0, 0.0, 0.0],
    [0.00096, 0.04438, 0.20306, 0.08111, 0.0, 0.0, 0.0, 0.0],
    [0.01557, 0.22682, 0.22026, 0.0, 0.0, 0.0, 0.0, 0.0],
    [0.03482, 0.07524, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0],
    [0.00014, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0],
]


@dataclass
class _BuildNode:
    is_boundary: bool
    ch: int = 0
    word_type: int = 0
    out_edges: list[tuple[int, float]] | None = None

    def __post_init__(self) -> None:
        if self.out_edges is None:
            self.out_edges = []


@dataclass
class _CharNode:
    ch: int
    word_type: int
    in_edges: list[tuple[bool, int, float]]


@dataclass
class _BoundaryNode:
    in_edges: list[tuple[bool, int, float]]


class WordAutomaton:
    """Exact CW Skimmer 2.1 WFST grammar compiler."""

    def __init__(self) -> None:
        self.nodes: list[_BuildNode] = []
        self.cur_wtype = 0
        self.root = self._add_state()
        self._build_all()
        self.char_nodes, self.boundary_nodes, self.root_idx = self._compile()

    def _add_state(self) -> int:
        idx = len(self.nodes)
        self.nodes.append(_BuildNode(is_boundary=True))
        return idx

    def _add_edge(self, src: int, dst: int, w: float) -> None:
        self.nodes[src].out_edges.append((dst, float(w)))

    def _add_pattern_branch(self, parent: int, ch_ord: int, w: float) -> int:
        for dst, _ in self.nodes[parent].out_edges:
            nd = self.nodes[dst]
            if not nd.is_boundary and nd.ch == ch_ord and nd.word_type == self.cur_wtype:
                for idx, (e_dst, e_w) in enumerate(self.nodes[parent].out_edges):
                    if e_dst == dst:
                        self.nodes[parent].out_edges[idx] = (dst, e_w + w)
                        break
                return dst
        nid = len(self.nodes)
        self.nodes.append(_BuildNode(is_boundary=False, ch=ch_ord, word_type=self.cur_wtype))
        self._add_edge(parent, nid, w)
        return nid

    def _add_str_edges(self, start: int, pattern: str, entry_w: float, scale: float, target: int) -> None:
        u = start
        w = entry_w * scale
        for c in pattern:
            u = self._add_pattern_branch(u, ord(c), w)
        self._add_edge(u, target, w ** 0.85)

    def _add_base_call(self, entry_node: int, scale: float) -> int:
        b_dig = self._add_state()
        for pat, w in CALLSIGN_PREFIX:
            self._add_str_edges(entry_node, pat, w, scale, b_dig)
        b_sfx = self._add_state()
        for pat, w in CALLSIGN_DIGIT:
            self._add_str_edges(b_dig, pat, w, scale, b_sfx)
        b_end = self._add_state()
        for pat, w in CALLSIGN_SUFFIX:
            self._add_str_edges(b_sfx, pat, w, scale, b_end)
        return b_end

    def _add_portable_prefix(self, entry_node: int, scale: float) -> int:
        b_out = self._add_state()
        for pat, w in PORTABLE_PREFIX:
            self._add_str_edges(entry_node, pat, w, scale, b_out)
        return b_out

    def _add_portable_suffix(self, entry_node: int, scale: float) -> int:
        b_out = self._add_state()
        for pat, w in PORTABLE_SUFFIX:
            self._add_str_edges(entry_node, pat, w, scale, b_out)
        return b_out

    def _build_callsign_wfst(self, prior: float) -> None:
        self.cur_wtype = 5
        w = CALLSIGN_STRUCTURE_WEIGHTS
        b_base1 = self._add_base_call(self.root, (w[0] + w[1] + w[2] + w[6] + w[7] + w[8]) * prior)
        self._add_edge(b_base1, self.root, w[0])

        s_slash1 = self._add_pattern_branch(b_base1, ord("/"), (w[6] + w[7] + w[8]) * prior)
        b_pp_tail = self._add_portable_prefix(s_slash1, (w[6] + w[7] + w[8]) * prior)
        self._add_edge(b_pp_tail, self.root, w[6])

        s_pp_head = self._add_portable_prefix(self.root, (w[3] + w[4] + w[5]) * prior)
        s_slash2 = self._add_pattern_branch(s_pp_head, ord("/"), (w[3] + w[4] + w[5]) * prior)
        b_base2 = self._add_base_call(s_slash2, (w[3] + w[4] + w[5]) * prior)
        self._add_edge(b_base2, self.root, w[3])

        b_sfx_entry = self._add_state()
        self._add_edge(b_base1, b_sfx_entry, (w[1] + w[2]) * prior)
        self._add_edge(b_pp_tail, b_sfx_entry, (w[7] + w[8]) * prior)
        self._add_edge(b_base2, b_sfx_entry, (w[4] + w[5]) * prior)

        s_slash3 = self._add_pattern_branch(
            b_sfx_entry, ord("/"), (w[1] + w[2] + w[7] + w[8] + w[4] + w[5]) * prior
        )
        b_sfx1 = self._add_portable_suffix(
            s_slash3, (w[1] + w[2] + w[7] + w[8] + w[4] + w[5]) * prior
        )
        self._add_edge(b_sfx1, self.root, (w[1] + w[4] + w[7]) * prior)

        w2 = (w[2] + w[5] + w[8]) * prior
        s_slash4 = self._add_pattern_branch(b_sfx1, ord("/"), w2)
        b_sfx2 = self._add_portable_suffix(s_slash4, w2)
        self._add_edge(b_sfx2, self.root, w2)

    def _build_all(self) -> None:
        self._build_callsign_wfst(CATEGORY_PRIORS[5])
        for wt, entries in (
            (1, WORDTYPE_1),
            (2, WORDTYPE_2),
            (3, WORDTYPE_3),
            (4, WORDTYPE_4),
            (0, WORDTYPE_0),
        ):
            self.cur_wtype = wt
            scale = CATEGORY_PRIORS[wt]
            for pat, w in entries:
                self._add_str_edges(self.root, pat, w, scale, self.root)

        for nd in self.nodes:
            tot = sum(w for _, w in nd.out_edges)
            if tot > 0.0:
                ln_tot = math.log(tot)
                nd.out_edges = [(dst, math.log(w) - ln_tot) for dst, w in nd.out_edges]

    def _compile(self) -> tuple[list[_CharNode], list[_BoundaryNode], int]:
        char_map: dict[int, int] = {}
        bnd_map: dict[int, int] = {}
        c_idx = 0
        b_idx = 0
        for nid in range(1, len(self.nodes)):
            if self.nodes[nid].is_boundary:
                bnd_map[nid] = b_idx
                b_idx += 1
            else:
                char_map[nid] = c_idx
                c_idx += 1
        bnd_map[0] = b_idx
        b_idx += 1

        char_nodes = [
            _CharNode(ch=self.nodes[nid].ch, word_type=self.nodes[nid].word_type, in_edges=[])
            for nid in range(1, len(self.nodes))
            if not self.nodes[nid].is_boundary
        ]
        boundary_nodes = [_BoundaryNode(in_edges=[]) for _ in range(b_idx)]

        for src_nid, nd in enumerate(self.nodes):
            src_is_bnd = nd.is_boundary
            src_mapped = bnd_map[src_nid] if src_is_bnd else char_map[src_nid]
            for dst_nid, lw in nd.out_edges:
                dst_nd = self.nodes[dst_nid]
                if dst_nd.is_boundary:
                    boundary_nodes[bnd_map[dst_nid]].in_edges.append((src_is_bnd, src_mapped, lw))
                else:
                    char_nodes[char_map[dst_nid]].in_edges.append((src_is_bnd, src_mapped, lw))

        return char_nodes, boundary_nodes, b_idx - 1


def _bessel_i0(x: float) -> float:
    term = 1.0
    acc = 1.0
    half_x = 0.5 * x
    for k in range(1, 25):
        term *= (half_x / k) ** 2
        acc += term
    return acc


def design_resampler_3_4(phases: int = 3, taps_per_phase: int = 16,
                         fs_high: float = 48000.0, fc_hz: float = 5700.0,
                         beta: float = 5.0) -> list[list[float]]:
    """Design a 3:4 rational polyphase low-pass FIR for 16 kHz -> 12 kHz."""
    total_taps = phases * taps_per_phase
    center = 0.5 * (total_taps - 1)
    fc = fc_hz / fs_high
    denom = _bessel_i0(beta)
    full = []
    for n in range(total_taps):
        k = n - center
        r = (2.0 * n / (total_taps - 1)) - 1.0
        w = _bessel_i0(beta * math.sqrt(max(0.0, 1.0 - r * r))) / denom
        sinc = (2.0 * fc) if k == 0.0 else math.sin(2.0 * math.pi * fc * k) / (math.pi * k)
        full.append(w * sinc)
    branches = []
    for p in range(phases):
        br = [full[p + r * phases] for r in range(taps_per_phase)]
        s = sum(br)
        branches.append([v / s for v in br])
    return branches


def q10(value: float) -> int:
    q = int(round(value * 1024.0))
    if not -32768 <= q <= 32767:
        raise ValueError(f"Q10 overflow for {value}: {q}")
    return q


def pack_src(src_is_bnd: bool, src_idx: int) -> int:
    if not 0 <= src_idx < 0x8000:
        raise ValueError(f"src_idx out of range: {src_idx}")
    return ((1 if src_is_bnd else 0) << 15) | src_idx


def emit_header(auto: WordAutomaton) -> str:
    assert all(len(nd.in_edges) == 1 for nd in auto.char_nodes)
    assert len({code for _, code in MORSE_TABLE}) == len(MORSE_TABLE)

    resamp = design_resampler_3_4()
    lines = [
        "/* Auto-generated by patch/gen_cw_skimmer_tables.py. Do not edit by hand. */",
        "#ifndef FTX1_CW_SKIMMER_TABLES_H",
        "#define FTX1_CW_SKIMMER_TABLES_H",
        "",
        "#include <stdint.h>",
        "",
        "enum {",
        f"    CW_WFST_CHAR_NODES = {len(auto.char_nodes)},",
        f"    CW_WFST_BND_NODES = {len(auto.boundary_nodes)},",
        f"    CW_WFST_ROOT_IDX = {auto.root_idx},",
        f"    CW_WFST_BND_EDGES = {sum(len(b.in_edges) for b in auto.boundary_nodes)},",
        f"    CW_MORSE_COUNT = {len(MORSE_TABLE)},",
        f"    CW_RESAMP_PHASES = {len(resamp)},",
        f"    CW_RESAMP_TAPS = {len(resamp[0])},",
        "};",
        "",
        "struct cw_wfst_char_node {",
        "    uint8_t ch;",
        "    uint8_t word_type;",
        "    uint16_t src_packed;",
        "    int16_t log_w_q10;",
        "};",
        "_Static_assert(sizeof(struct cw_wfst_char_node) == 6, \"char node size\");",
        "",
        "struct cw_wfst_edge {",
        "    uint16_t src_packed;",
        "    int16_t log_w_q10;",
        "};",
        "_Static_assert(sizeof(struct cw_wfst_edge) == 4, \"edge size\");",
        "",
        "struct cw_morse_entry {",
        "    uint8_t len;",
        "    uint8_t bits;",
        "    char text[2];",
        "};",
        "_Static_assert(sizeof(struct cw_morse_entry) == 4, \"morse entry size\");",
        "",
        "static const struct cw_wfst_char_node cw_wfst_chars[CW_WFST_CHAR_NODES] = {",
    ]

    for nd in auto.char_nodes:
        src_is_bnd, src_idx, lw = nd.in_edges[0]
        lines.append(
            f"    {{{nd.ch}, {nd.word_type}, {pack_src(src_is_bnd, src_idx)}u, {q10(lw)}}},"
        )
    lines.append("};")
    lines.append("")

    offsets = [0]
    edges: list[tuple[int, int]] = []
    for bnd in auto.boundary_nodes:
        for src_is_bnd, src_idx, lw in bnd.in_edges:
            edges.append((pack_src(src_is_bnd, src_idx), q10(lw)))
        offsets.append(len(edges))

    lines.append("static const uint16_t cw_wfst_bnd_off[CW_WFST_BND_NODES + 1] = {")
    lines.append("    " + ", ".join(f"{o}u" for o in offsets))
    lines.append("};")
    lines.append("")
    lines.append("static const struct cw_wfst_edge cw_wfst_bnd_edges[CW_WFST_BND_EDGES] = {")
    for i in range(0, len(edges), 4):
        chunk = edges[i:i + 4]
        lines.append("    " + ", ".join(f"{{{sp}u, {lw}}}" for sp, lw in chunk) + ",")
    lines.append("};")
    lines.append("")

    lines.append("static const struct cw_morse_entry cw_morse_table[CW_MORSE_COUNT] = {")
    for text, code in MORSE_TABLE:
        assert 1 <= len(code) <= 8 and 1 <= len(text) <= 2
        bits = 0
        for idx, ch in enumerate(code):
            if ch == "-":
                bits |= 1 << idx
        t0 = text[0]
        t1 = text[1] if len(text) > 1 else "\\0"
        lines.append(f"    {{{len(code)}, 0x{bits:02x}u, {{'{t0}', '{t1}'}}}},")
    lines.append("};")
    lines.append("")

    lines.append("static const float cw_element_priors[5] = {")
    lines.append("    " + ", ".join(f"{v:.8f}f" for v in PRIORS))
    lines.append("};")
    lines.append("")
    lines.append("static const float cw_init_mu[5] = {")
    lines.append("    " + ", ".join(f"{v:.8f}f" for v in INIT_MU))
    lines.append("};")
    lines.append("")
    lines.append("static const float cw_init_var[5] = {")
    lines.append("    " + ", ".join(f"{v:.8f}f" for v in INIT_VAR))
    lines.append("};")
    lines.append("")
    lines.append("static const float cw_init_cov[5][5] = {")
    for row in INIT_COV:
        lines.append("    {" + ", ".join(f"{v:.8f}f" for v in row) + "},")
    lines.append("};")
    lines.append("")
    lines.append("static const float cw_init_prec[5][5] = {")
    for row in INIT_PREC:
        lines.append("    {" + ", ".join(f"{v:.8f}f" for v in row) + "},")
    lines.append("};")
    lines.append("")

    log_p_mark = [
        math.log(math.comb(7, n_dit) * (0.58 ** n_dit) * (0.42 ** (7 - n_dit)))
        for n_dit in range(8)
    ]
    lines.append("static const float cw_log_p_mark[8] = {")
    lines.append("    " + ", ".join(f"{v:.8e}f" for v in log_p_mark))
    lines.append("};")
    lines.append("")

    log_p_space = []
    for n_word in range(6):
        for n_char in range(6 - n_word):
            n_intra = 7 - n_char - n_word
            log_p_space.append(math.log(1e-9 + P_SPACE[n_intra][n_char]))
    assert len(log_p_space) == 21
    lines.append("static const float cw_log_p_space[21] = {")
    for i in range(0, len(log_p_space), 4):
        lines.append("    " + ", ".join(f"{v:.8e}f" for v in log_p_space[i:i + 4]) + ",")
    lines.append("};")
    lines.append("")

    lines.append("static const float cw_resamp_coeff[CW_RESAMP_PHASES][CW_RESAMP_TAPS] = {")
    for row in resamp:
        lines.append("    {" + ", ".join(f"{v:.9e}f" for v in row) + "},")
    lines.append("};")
    lines.append("")

    cos_qtr = [math.cos(2.0 * math.pi * i / 1024.0) for i in range(257)]
    lines.append("static const float cw_cos_qtr[257] = {")
    for i in range(0, len(cos_qtr), 4):
        lines.append("    " + ", ".join(f"{v:.9e}f" for v in cos_qtr[i:i + 4]) + ",")
    lines.append("};")
    lines.append("")
    lines.append("#endif")
    return "\n".join(lines) + "\n"


def verify_against_ref(auto: WordAutomaton) -> None:
    ref_dir = Path(r"C:\Users\serna\AppData\Local\Temp\cwsk_research\cw_reimpl")
    if not (ref_dir / "word_segmenter.py").exists():
        print("WARN: reference word_segmenter.py not present; skipping ref check")
        return
    sys.path.insert(0, str(ref_dir))
    import word_segmenter as ref_ws

    ref = ref_ws._get_automaton()
    assert len(auto.char_nodes) == len(ref.char_nodes), (len(auto.char_nodes), len(ref.char_nodes))
    assert len(auto.boundary_nodes) == len(ref.boundary_nodes)
    assert auto.root_idx == ref.root_idx

    max_err = 0.0
    for a, r in zip(auto.char_nodes, ref.char_nodes, strict=True):
        assert a.ch == r.ch and a.word_type == r.word_type
        assert len(a.in_edges) == len(r.in_edges) == 1
        assert a.in_edges[0][:2] == r.in_edges[0][:2]
        lw_q = q10(a.in_edges[0][2]) / 1024.0
        max_err = max(max_err, abs(lw_q - r.in_edges[0][2]))

    for ba, br in zip(auto.boundary_nodes, ref.boundary_nodes, strict=True):
        assert len(ba.in_edges) == len(br.in_edges)
        for ea, er in zip(ba.in_edges, br.in_edges, strict=True):
            assert ea[:2] == er[:2]
            lw_q = q10(ea[2]) / 1024.0
            max_err = max(max_err, abs(lw_q - er[2]))

    assert max_err < 0.001, max_err
    resamp = design_resampler_3_4()
    # Check passband flatness up to 4.3 kHz and alias rejection around 7.5..8 kHz.
    def mag_db(freq_hz: float) -> float:
        total_taps = len(resamp) * len(resamp[0])
        full = [resamp[n % 3][n // 3] / 3.0 for n in range(total_taps)]
        omega = 2.0 * math.pi * freq_hz / 48000.0
        re = sum(h * math.cos(omega * n) for n, h in enumerate(full))
        im = sum(-h * math.sin(omega * n) for n, h in enumerate(full))
        return 20.0 * math.log10(max(math.hypot(re, im), 1e-12))

    pb_max = max(abs(mag_db(f)) for f in (0.0, 600.0, 1500.0, 3000.0, 4000.0, 4300.0))
    sb_max = max(mag_db(f) for f in (7500.0, 8000.0, 12000.0, 16000.0))
    assert pb_max < 0.2 and sb_max < -45.0, (pb_max, sb_max)
    print(f"PASS: verified WFST ({len(auto.char_nodes)} char nodes, {len(auto.boundary_nodes)} bnd nodes, "
          f"{sum(len(b.in_edges) for b in auto.boundary_nodes)} bnd edges, max Q10 err={max_err:.6f}); "
          f"3:4 resampler 0..4kHz ripple={pb_max:.2f} dB, >=7.5kHz stop={sb_max:.1f} dB")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "-o", "--out",
        type=Path,
        default=Path(__file__).resolve().parent / "payload" / "cw_skimmer_tables.h",
    )
    parser.add_argument("--verify-ref", action="store_true")
    args = parser.parse_args()

    auto = WordAutomaton()
    if args.verify_ref:
        verify_against_ref(auto)
    header = emit_header(auto)
    args.out.write_text(header, encoding="ascii")
    print(f"Wrote {args.out} ({len(header)} bytes source)")


if __name__ == "__main__":
    main()
