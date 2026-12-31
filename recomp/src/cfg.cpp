#include "cfg.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <ranges>
#include <set>
#include <tuple>
#include <utility>

namespace qilin {

using ppc::Insn;
using ppc::Op;

namespace {

constexpr unsigned kCtr = 9;            // SPR number of CTR
constexpr uint32_t kTableWindow = 48;   // instructions searched back from a bctr (CodeWarrior schedules the bound
                                        // check up to 38 before it in Wii Sports)
constexpr size_t kMaxHeuristicTable = 1024;

bool branch_always(unsigned bo) { return (bo & 0x14) == 0x14; }

// Does the instruction (possibly) write GPR r? A call may write the
// registers the PowerPC EABI doesn't preserve (r0, r3-r12); the string loads
// may write anything. `reads_pc`: the instruction is a `bl` to the next
// instruction, which only puts the PC in LR and calls nothing.
bool writes_gpr(const Insn& in, unsigned r, bool reads_pc = false) {
    const ppc::Spec& s = ppc::spec(in.op);
    if ((s.flags & ppc::kLk) && in.lk()) return !reads_pc && (r == 0 || (r >= 3 && r <= 12));
    if (in.op == Op::lswi || in.op == Op::lswx) return true;
    if ((s.flags & (ppc::kLoad | ppc::kStore)) && (s.flags & (ppc::kRaNonZero | ppc::kRaNotZeroOrRd)) &&
        in.ra() == r)
        return true;  // update forms write their base
    if (s.flags & (ppc::kStore | ppc::kFloat)) return false;
    if (in.op == Op::mtmsr || in.op == Op::mtsrin) return false;  // read rS
    // Cache operations only read their address registers (dcbz_l names rA as its first operand,
    // which read as a write of it: a jump table's or an address's definition was lost past one).
    if (s.flags & ppc::kCache) return false;
    if (in.op == Op::lmw) return in.rd() <= r;
    if (s.operands[0] == ppc::Opnd::rD) return in.rd() == r;
    if (s.operands[0] == ppc::Opnd::rA) return in.ra() == r;
    return false;
}

// Code above `in` can reach the instruction after it only by falling through it.
bool ends_straight_line(const Insn& in) { return Cfg::is_terminator(in); }

constexpr uint32_t kNop = 0x60000000u;  // ori r0,r0,0: CodeWarrior's alignment padding, as zero is

// Does the instruction (possibly) write condition register field `crf`? A
// call may change cr0, cr1 and cr5-cr7 (the EABI keeps cr2-cr4).
bool writes_cr_field(const Insn& in, unsigned crf) {
    const ppc::Spec& s = ppc::spec(in.op);
    if ((s.flags & ppc::kLk) && in.lk()) return crf <= 1 || crf >= 5;
    switch (in.op) {
    case Op::cmp: case Op::cmpi: case Op::cmpl: case Op::cmpli:
    case Op::fcmpu: case Op::fcmpo: case Op::ps_cmpu0: case Op::ps_cmpo0: case Op::ps_cmpu1: case Op::ps_cmpo1:
    case Op::mcrf: case Op::mcrxr: case Op::mcrfs:
        return in.crfd() == crf;
    case Op::mtcrf: return (((in.word >> 12) & 0xFF) & (0x80u >> crf)) != 0;
    case Op::andi_rc: case Op::andis_rc: case Op::addic_rc: case Op::stwcx_rc: return crf == 0;
    case Op::crand: case Op::crandc: case Op::creqv: case Op::crnand: case Op::crnor: case Op::cror:
    case Op::crorc: case Op::crxor:
        return in.rd() / 4 == crf;  // crbD is in the rD field
    default: break;
    }
    if ((s.flags & ppc::kRc) && in.rc())  // a record form: integer ones write cr0, floating-point ones cr1
        return crf == ((s.flags & (ppc::kFloat | ppc::kPaired)) ? 1u : 0u);
    return false;
}

}  // namespace

const char* origin_name(Origin o) {
    switch (o) {
    case Origin::Entry: return "entry";
    case Origin::Call: return "call";
    case Origin::TailCall: return "tail-call";
    case Origin::ImmPtr: return "imm-ptr";
    case Origin::DataPtr: return "data-ptr";
    case Origin::Gap: return "gap";
    }
    return "?";
}

std::string percent(uint64_t part, uint64_t whole, int decimals) {
    if (whole == 0) return "n/a";
    uint64_t scale = 100;
    for (int i = 0; i < decimals; ++i) scale *= 10;
    const uint64_t v = (part * scale + whole / 2) / whole;
    uint64_t div = 1;
    for (int i = 0; i < decimals; ++i) div *= 10;
    if (decimals == 0) return std::format("{}%", v);
    return std::format("{}.{:0{}}%", v / div, v % div, decimals);
}

struct Cfg::Explored {
    Function f;
    // Tail-call targets at clean boundaries that aren't starts yet: (branch, target).
    std::vector<std::pair<uint32_t, uint32_t>> new_tails;
};

Cfg::Cfg(const Dol& dol) : dol_(dol) {
    for (const DolSection& s : dol.sections)
        if (s.text) text_.push_back(&s);
    if (!text_.empty()) {
        text_lo_ = text_.front()->address;
        text_hi_ = text_.back()->end();
        decoded_.reserve((text_hi_ - text_lo_) / 4);
        for (uint32_t a = text_lo_; a < text_hi_; a += 4)
            decoded_.push_back(dol.text_section_at(a) ? ppc::decode(dol.u32(a)) : Insn{});
    }
}

bool Cfg::in_text(uint32_t a) const { return a % 4 == 0 && dol_.text_section_at(a) != nullptr; }

Insn Cfg::insn(uint32_t a) const {
    if (!in_text(a)) return {};
    return decoded_[(a - text_lo_) / 4];
}

bool Cfg::is_terminator(const Insn& in) {
    switch (in.op) {
    case Op::b: return !in.lk();
    // bc with BO 1z1zz branches always: hand-written code's `bc 20,0,target` is a `b`, and the
    // straight-line walks (definitions, jump-table bounds, boundaries) ran on past it.
    case Op::bc:
    case Op::bclr:
    case Op::bcctr: return !in.lk() && branch_always(in.rd());
    case Op::rfi: return true;
    case Op::tw:
    case Op::twi: return in.rd() == 31;  // trap unconditionally
    default: return false;
    }
}

bool Cfg::sets_up_frame(uint32_t a) const {
    // stwu r1,-n(r1), possibly after mflr r0 (mfspr r0,LR)
    for (uint32_t p = a; p < a + 8; p += 4) {
        const Insn in = insn(p);
        if (in.op == Op::stwu && in.rd() == 1 && in.ra() == 1 && in.simm() < 0) return true;
        if (!(in.op == Op::mfspr && in.spr() == 8 && in.rd() == 0)) return false;
    }
    return false;
}

// Unreachable code CodeWarrior leaves right after a function's last
// instruction, which belongs to that function: a lone blr (after a final tail
// call, a trap, or another blr), or an epilogue that tears the frame down
// (`addi r1, r1, n` ... `blr`) after a final call through `bctr`. Returns its
// length in words, 0 if `a` isn't such code. Callers check that nothing
// branches to it or points at it: then it's a function of its own.
uint32_t Cfg::leftover_words(uint32_t a) const {
    auto it = funcs_.upper_bound(a - 4);
    if (!in_text(a - 4) || it == funcs_.begin()) return 0;
    --it;
    if (it->second.end != a || !is_terminator(insn(a - 4))) return 0;
    if (insn(a).word == 0x4E800020u) return 1;
    const Insn last = insn(a - 4);
    if (!((last.op == Op::b || last.op == Op::bcctr) && !last.lk())) return 0;
    bool teardown = false;
    for (uint32_t p = a, n = 1; n <= 16 && in_text(p); p += 4, ++n) {
        const Insn in = insn(p);
        if (!in.valid() || (in.op == Op::stwu && in.ra() == 1)) return 0;
        if (in.op == Op::addi && in.rd() == 1 && in.ra() == 1 && in.simm() > 0) teardown = true;
        if (is_terminator(in)) return teardown && in.op == Op::bclr ? n : 0;
    }
    return 0;
}

bool Cfg::clean_boundary(uint32_t a) const {
    const DolSection* s = in_text(a) ? dol_.text_section_at(a) : nullptr;
    if (!s || !insn(a).valid()) return false;
    if (a == s->address) return true;
    // Over CodeWarrior's nop padding to what is before it: a run of nops
    // after a function's last instruction is padding, not a function.
    uint32_t p = a - 4;
    while (p > s->address && insn(p).word == kNop) p -= 4;
    const Insn prev = insn(p);
    if (prev.word == kNop) return true;  // nops from the section start
    return prev.word == 0 || is_terminator(prev);
}

uint32_t Cfg::bound_of(uint32_t start) const {
    const DolSection* s = dol_.text_section_at(start);
    auto next = starts_.upper_bound(start);
    if (next != starts_.end() && next->first < s->end()) return next->first;
    return s->end();
}

void Cfg::add_start(uint32_t a, Origin o) {
    if (dropped_.contains(a) || !in_text(a)) return;
    auto [it, inserted] = starts_.try_emplace(a, o);
    if (!inserted && o < it->second) it->second = o;
}

// CodeWarrior's switch:
//     cmplwi  crN, rI, N        (or a bound of N + 1 checked with bge)
//     bgt     crN, default
//     lis     rX, table@ha
//     slwi    rB, rI, 2
//     addi    rA, rX, table@l
//     lwzx    rT, rA, rB
//     mtctr   rT
//     bctr
// in any order the scheduler chose, all on the straight line into the bctr.
// Where the function containing `a` most likely starts, before any analysis
// has found it: the nearest stack-frame set-up (stwu r1, -n(r1)) at a clean
// boundary, or the section start.
uint32_t Cfg::prologue_before(uint32_t lo, uint32_t a) const {
    for (uint32_t p = a; p > lo;) {
        p -= 4;
        const Insn in = insn(p);
        if (in.op == Op::stwu && in.rd() == 1 && in.ra() == 1 && in.simm() < 0 && clean_boundary(p)) return p;
    }
    return lo;
}

// The value of a callee-saved register that the code from `start` to `at`
// sets once, to an address: `lis rX, hi`, possibly followed by
// `addi rX, rX, lo` (or `ori`), as CodeWarrior does for a function's data pool. Calls preserve
// r14-r31 under the EABI, so they don't count as writes.
std::optional<uint32_t> Cfg::constant_reg(uint32_t start, uint32_t at, unsigned r) const {
    if (r == 0 || r == 1 || r == 2 || r == 13) return std::nullopt;
    const bool preserved = r >= 14;  // a volatile register qualifies only with no call after its writer
    std::vector<uint32_t> writers;
    for (uint32_t p = start; p < at; p += 4) {
        const Insn in = insn(p);
        if (!in.valid()) return std::nullopt;
        const bool call = (ppc::spec(in.op).flags & ppc::kLk) && in.lk() && !not_calls_.contains(p);
        if (call && !preserved && !writers.empty()) return std::nullopt;
        if (!call && writes_gpr(in, r, not_calls_.contains(p))) writers.push_back(p);
    }
    if (writers.size() == 1) {  // lis rX, hi alone: the low half is added where it's used
        const Insn hi = insn(writers[0]);
        if (hi.op == Op::addis && hi.ra() == 0) return hi.uimm() << 16;
        return std::nullopt;
    }
    if (writers.size() != 2) return std::nullopt;
    const Insn hi = insn(writers[0]), lo = insn(writers[1]);
    if (hi.op != Op::addis || hi.ra() != 0) return std::nullopt;
    if (lo.op == Op::addi && lo.ra() == r) return (hi.uimm() << 16) + static_cast<uint32_t>(lo.simm());
    if (lo.op == Op::ori && lo.rd() == r) return (hi.uimm() << 16) | lo.uimm();
    return std::nullopt;
}

bool Cfg::resolve_table(uint32_t start, uint32_t bound, uint32_t at, JumpTable& out) const {
    const uint32_t lo = std::max(start, at >= kTableWindow * 4 ? at - kTableWindow * 4 : 0u);
    // The function's direct branches (not calls), by target, from all of its
    // span: a join is an instruction some branch reaches besides the one above it.
    // (Up to 4096 words past the bctr: the scan of unexplored code passes the
    // section's end as the bound.)
    std::map<uint32_t, std::vector<uint32_t>> branches_to;
    const uint32_t scan_end = bound - at > 0x4000 ? at + 0x4000 : bound;
    for (uint32_t q = start; q < scan_end && in_text(q); q += 4) {
        const Insn b = insn(q);
        if ((b.op == Op::b || b.op == Op::bc) && !b.lk()) branches_to[b.branch_target(q)].push_back(q);
    }
    // The latest instruction before `before` that writes GPR r, walking back
    // on the straight line. Where the code above can't fall through (an early
    // return, say), the walk continues from the one branch in the function
    // that jumps there, if there is exactly one. Where another path joins the
    // line (a label something branches to), the register may come from either
    // path: no single definition.
    auto def_of = [&](unsigned r, uint32_t before) -> std::optional<uint32_t> {
        uint32_t p = before;
        for (int steps = 0; steps < 64 && p > start; ++steps) {
            const Insn in = insn(p - 4);
            if (!in.valid()) return std::nullopt;
            const auto joined = branches_to.find(p);
            if (ends_straight_line(in)) {
                if (joined == branches_to.end() || joined->second.size() != 1) return std::nullopt;
                p = joined->second.front();
                continue;
            }
            if (joined != branches_to.end()) return std::nullopt;
            p -= 4;
            if (writes_gpr(in, r, not_calls_.contains(p))) return p;
        }
        return std::nullopt;
    };
    // The one instruction whose value GPR r holds at `before` on every path of the function that comes there
    // (a loop's head, say, which its last branch reaches too), or none. A switch's cases, which nothing
    // branches to, come from the bctr above them.
    auto reaching = [&](unsigned r, uint32_t before) -> std::optional<uint32_t> {
        std::optional<uint32_t> found;
        std::set<uint32_t> seen;
        std::vector<uint32_t> work{before};
        while (!work.empty()) {
            const uint32_t p = work.back();
            work.pop_back();
            if (!seen.insert(p).second) continue;
            if (p <= start) return std::nullopt;  // as the caller left it
            // Instruction q ran before p: it wrote the register, or what is before q did.
            const auto from = [&](uint32_t q) {
                if (!insn(q).valid()) return false;
                if (!writes_gpr(insn(q), r, not_calls_.contains(q))) return work.push_back(q), true;
                if (found && *found != q) return false;
                found = q;
                return true;
            };
            const bool falls = !ends_straight_line(insn(p - 4));
            if (falls && !from(p - 4)) return std::nullopt;
            const auto joined = branches_to.find(p);
            if (joined != branches_to.end()) {
                for (const uint32_t q : joined->second)
                    if (!from(q)) return std::nullopt;
            } else if (!falls) {
                uint32_t q = p - 4;
                while (q > start && !(insn(q).op == Op::bcctr && !insn(q).lk())) q -= 4;
                if (q <= start) {
                    // A NOP after a terminating instruction can be alignment padding.
                    if (insn(p).word == 0x60000000u) continue;
                    return std::nullopt;
                }
                if (!from(q)) return std::nullopt;
            }
        }
        return found;
    };
    // A switch in a loop whose index the compiler made step by itself: the table is indexed by rB, which goes
    // by 4 a turn, and the bound is checked on another register, rI, which goes by 1. rB is 4 * rI at the
    // switch when: the last writes of rB and rI above it set both to 0, or rB to rI << 2; every branch that comes
    // into the code between there and the loop's last branch back starts in it; in it each is written once, one
    // step, the two steps on one line; no call is in it, unless both registers live through calls; and no data
    // but this table points into it. Whether that is so for rB and rI.
    auto steps_with = [&](unsigned rb, unsigned ri, uint32_t table) {
        if (rb == ri || rb < 3 || ri < 3 || rb == 13 || ri == 13) return false;
        const auto is_call = [&](uint32_t p) {
            return insn(p).valid() && (ppc::spec(insn(p).op).flags & ppc::kLk) && insn(p).lk() && !not_calls_.contains(p);
        };
        // No branch leaves or joins between the instructions x and y.
        const auto one_line = [&](uint32_t x, uint32_t y) {
            for (uint32_t p = std::min(x, y); p < std::max(x, y); p += 4) {
                const Insn in = insn(p);
                if (!in.valid() || ends_straight_line(in) || in.op == Op::bc || in.op == Op::bclr || in.op == Op::bcctr || is_call(p) ||
                    branches_to.contains(p + 4))
                    return false;
            }
            return true;
        };
        const auto adds = [&](uint32_t p, unsigned r, unsigned from, int32_t by) {
            const Insn in = insn(p);
            return in.op == Op::addi && in.rd() == r && in.ra() == from && in.simm() == by;
        };
        std::optional<uint32_t> set_b, set_i;
        for (uint32_t p = start; p < at; p += 4) {
            if (!insn(p).valid()) return false;
            if (writes_gpr(insn(p), rb, not_calls_.contains(p))) set_b = p;
            if (writes_gpr(insn(p), ri, not_calls_.contains(p))) set_i = p;
        }
        if (!set_b || !set_i) return false;
        const Insn b = insn(*set_b);
        const bool shifted = b.op == Op::rlwinm && b.ra() == rb && b.rd() == ri && b.rb() == 2 && b.mb() == 0 && b.me() == 29 && *set_i < *set_b;
        if (!shifted && !(adds(*set_b, rb, 0, 0) && adds(*set_i, ri, 0, 0) && one_line(*set_b, *set_i))) return false;
        const uint32_t first = shifted ? *set_b : std::min(*set_b, *set_i), head = std::max(*set_b, *set_i) + 4;
        uint32_t end = at;
        for (bool grew = true; grew;) {
            grew = false;
            for (auto it = branches_to.lower_bound(head); it != branches_to.end() && it->first <= end; ++it)
                for (const uint32_t from : it->second) {
                    if (from < first) return false;  // comes in past the first values
                    if (from > end) end = from, grew = true;
                }
        }
        std::optional<uint32_t> step_b, step_i;
        for (uint32_t p = head; p <= end; p += 4) {
            if (!insn(p).valid() || (is_call(p) && (rb < 14 || ri < 14))) return false;
            if (writes_gpr(insn(p), rb, not_calls_.contains(p)) && std::exchange(step_b, p)) return false;
            if (writes_gpr(insn(p), ri, not_calls_.contains(p)) && std::exchange(step_i, p)) return false;
        }
        if (!step_b || !step_i || !one_line(*step_b, *step_i)) return false;
        if (!(adds(*step_b, rb, rb, 4) && adds(*step_i, ri, ri, 1)) && !(adds(*step_b, rb, rb, -4) && adds(*step_i, ri, ri, -1))) return false;
        for (const DolSection& s : dol_.sections) {
            if (s.text) continue;
            bool own = false;  // in this switch's table, which may well point there
            for (uint32_t a = (s.address + 3) & ~3u; a + 4 <= s.address + s.size && dol_.mapped(a, 4); a += 4) {
                const uint32_t v = dol_.u32(a);
                own = a == table || (own && v >= start && v < bound && v % 4 == 0);
                if (!own && v >= head && v <= end) return false;
            }
        }
        return true;
    };
    // mtctr rT, with nothing else writing CTR in between, and no branch into the line after it
    // (the bctr included): another path there brings a CTR from somewhere else.
    std::optional<uint32_t> mt;
    for (uint32_t p = at; p > lo && !mt;) {
        p -= 4;
        const Insn in = insn(p);
        if (!in.valid() || ends_straight_line(in) || branches_to.contains(p + 4)) break;
        if (in.op == Op::mtspr && in.spr() == kCtr) mt = p;
        // A call between the mtctr and the bctr leaves CTR as the callee left it (the EABI
        // doesn't preserve it): not the table's entry.
        else if ((ppc::spec(in.op).flags & ppc::kLk) && in.lk() && !not_calls_.contains(p)) break;
        else if (in.op == Op::bc || in.op == Op::bcctr || in.op == Op::bclr) {
            if (!(in.rd() & 4)) break;  // decrements CTR
        }
    }
    if (!mt) return false;
    const auto lw = def_of(insn(*mt).rd(), *mt);
    if (!lw || insn(*lw).op != Op::lwzx) return false;
    const Insn load = insn(*lw);
    // lwzx adds its two registers: the table's address may be either of them.
    const auto attempt = [&](unsigned base_r, unsigned index_r) -> bool {
        // The table address: lis rX, hi; addi rA, rX, lo (or ori).
        const auto base_def = def_of(base_r, *lw);
        if (!base_def) return false;
        const Insn base = insn(*base_def);
        if (!((base.op == Op::addi && base.ra() != 0) || base.op == Op::ori)) return false;
        const unsigned high_reg = base.op == Op::addi ? base.ra() : base.rd();  // ori rA, rS, uimm: rS is in the rD field
        const uint32_t low = base.op == Op::addi ? static_cast<uint32_t>(base.simm()) : base.uimm();
        std::optional<uint32_t> high_value;
        if (const auto hi_def = def_of(high_reg, *base_def)) {
            const Insn high = insn(*hi_def);
            if (high.op != Op::addis || high.ra() != 0) return false;
            high_value = high.uimm() << 16;
        } else {
            high_value = constant_reg(start, at, high_reg);  // a data-pool base set up earlier
        }
        if (!high_value) {  // a register set more than once in the function, but on all ways here by the same lis
            const auto hi_def = reaching(high_reg, *base_def);
            if (hi_def && insn(*hi_def).op == Op::addis && insn(*hi_def).ra() == 0) high_value = insn(*hi_def).uimm() << 16;
        }
        if (!high_value) return false;
        const uint32_t table = base.op == Op::ori ? (*high_value | low) : (*high_value + low);
        const DolSection* data = dol_.section_at(table);
        if (!data || data->text || table % 4) return false;
        // The index: slwi rB, rI, 2, or clrlslwi rB, rI, n, 2 (rlwinm rB, rI, 2, n - 2, 29),
        // which keeps the index below 2^(32 - n) by itself (a switch on a byte).
        // Or no such line above it: an index that steps by 4 in a loop (steps_with).
        const auto shift_def = def_of(index_r, *lw);
        const Insn shift = insn(shift_def.value_or(*lw));
        const bool stepped = !shift_def;
        if (!stepped && (shift.op != Op::rlwinm || shift.rb() != 2 || shift.mb() > 29 || shift.me() != 29)) return false;
        unsigned index = stepped ? 0u : shift.rd();  // rlwinm rA, rS, ...: rS is in the rD field
        std::optional<uint32_t> mask_count;
        if (!stepped && shift.mb() > 0 && 30 - shift.mb() <= 10) mask_count = 1u << (30 - shift.mb());

        // The bound: cmplwi crN, rI, N, then a conditional branch out of the
        // straight line, bgt crN (index > N) or bge crN (index >= N), with
        // nothing writing crN between them. The scheduler may put the compare,
        // the branch and the shift in any order on the line into the bctr; rI
        // must hold the same value at the compare as at the shift.
        std::vector<uint32_t> line;  // the straight line into the bctr, latest first
        for (uint32_t p = at; p > lo;) {
            p -= 4;
            const Insn in = insn(p);
            if (!in.valid() || ends_straight_line(in) || (p + 4 != at && branches_to.contains(p + 4))) break;
            line.push_back(p);
        }
        const auto on_line = [&](uint32_t a) { return std::ranges::find(line, a) != line.end(); };
        const auto index_kept = [&](uint32_t c) {  // rI unchanged between the compare at c and the shift
            if (stepped) {  // (or the load)
                for (uint32_t q = c + 4; q < *lw; q += 4)
                    if (writes_gpr(insn(q), index_r, not_calls_.contains(q)) || writes_gpr(insn(q), index, not_calls_.contains(q))) return false;
                return c < *lw;
            }
            if (!on_line(*shift_def)) return false;
            const uint32_t from = std::min(c, *shift_def) + 4, to = std::max(c, *shift_def);
            for (uint32_t q = from; q < to; q += 4)
                if (writes_gpr(insn(q), index, not_calls_.contains(q))) return false;
            return !(c > *shift_def && shift.ra() == index);  // an in-place shift changed rI before the compare
        };
        std::optional<uint32_t> count;
        for (size_t k = 0; k < line.size() && !count; ++k) {
            const Insn cmp = insn(line[k]);
            if (cmp.op != Op::cmpli) continue;
            if (stepped) index = cmp.ra();
            if (cmp.ra() != index || !index_kept(line[k]) || (stepped && !steps_with(index_r, index, table))) continue;
            const unsigned crf = cmp.crfd();
            // A branch after the compare that tests crN before anything rewrites it.
            for (size_t j = k; j-- > 0;) {
                const Insn in = insn(line[j]);
                if ((in.op == Op::bc || in.op == Op::bclr) && !in.lk() && in.ra() / 4 == crf) {  // bgt default, or bgtlr
                    const unsigned bit = in.ra() % 4, bo = in.rd() & 0x1E;
                    if (bit == 1 && bo == 12) count = cmp.uimm() + 1;  // bgt: branch if index > N
                    else if (bit == 0 && bo == 4) count = cmp.uimm();  // bge: branch unless index < N
                    if (count) break;
                }
                if (writes_cr_field(in, crf)) break;
            }
        }
        if (stepped && !count) return false;
        if (count && mask_count) count = std::min(*count, *mask_count);
        JumpTable t;
        t.at = at;
        t.table = table;
        auto plausible = [&](uint32_t target) { return target >= start && target < bound && in_text(target) && insn(target).valid(); };
        // The mask's bound alone proves the table only if every entry it allows
        // is code here (else a compare the search missed bounds it more tightly).
        if (!count && mask_count && dol_.mapped(table, 4 * *mask_count) &&
            std::ranges::all_of(std::views::iota(0u, *mask_count), [&](uint32_t k) { return plausible(dol_.u32(table + 4 * k)); }))
            count = mask_count;
        if (count) {
            if (*count == 0 || !dol_.mapped(table, 4 * *count)) return false;
            for (uint32_t k = 0; k < *count; ++k) {
                const uint32_t target = dol_.u32(table + 4 * k);
                if (!plausible(target)) return false;
                t.entries.push_back(target);
            }
            t.proven = true;
        } else {
            for (uint32_t k = 0; k < kMaxHeuristicTable && dol_.mapped(table + 4 * k, 4); ++k) {
                const uint32_t target = dol_.u32(table + 4 * k);
                if (!plausible(target)) break;
                t.entries.push_back(target);
            }
            if (t.entries.empty()) return false;
        }
        t.targets = t.entries;
        std::ranges::sort(t.targets);
        t.targets.erase(std::ranges::unique(t.targets).begin(), t.targets.end());
        out = std::move(t);
        return true;
    };
    if (load.ra() == 0) return false;  // rA = 0 reads the literal zero, not a register
    return attempt(load.ra(), load.rb()) || (load.rb() != 0 && attempt(load.rb(), load.ra()));
}

Cfg::Explored Cfg::explore(uint32_t start, uint32_t bound) const {
    Explored r;
    Function& f = r.f;
    f.start = start;
    f.bound = bound;
    f.origin = starts_.at(start);
    std::vector<bool> seen((bound - start) / 4, false);
    std::vector<uint32_t> work{start};
    f.leaders.insert(start);
    const DolSection* section = dol_.text_section_at(start);

    // Where an unconditional or conditional branch goes; returns the address
    // to explore, if it's inside this function.
    auto branch_to = [&](uint32_t from, uint32_t target) -> std::optional<uint32_t> {
        // A stack frame is only ever set up at a function's entry, so a
        // branch to a frame set-up at a clean boundary is a tail call, even
        // into what looked like this function.
        if (target > start && target < bound && sets_up_frame(target) && clean_boundary(target)) {
            f.tails.insert(target);
            r.new_tails.emplace_back(from, target);
            return std::nullopt;
        }
        if (target >= start && target < bound && in_text(target)) {
            f.leaders.insert(target);
            return target;
        }
        if (starts_.contains(target)) f.tails.insert(target);
        else if (clean_boundary(target)) {
            f.tails.insert(target);
            r.new_tails.emplace_back(from, target);
        } else {
            f.escapes.push_back(from);
        }
        return std::nullopt;
    };

    while (!work.empty()) {
        uint32_t a = work.back();
        work.pop_back();
        for (;;) {
            const size_t i = (a - start) / 4;
            if (seen[i]) break;
            seen[i] = true;
            f.insns.push_back(a);
            const Insn in = insn(a);
            if (!in.valid()) {
                f.bad.push_back(a);
                break;
            }
            bool next = true;
            switch (in.op) {
            case Op::b:
            case Op::bc: {
                const uint32_t target = in.branch_target(a);
                const bool always = in.op == Op::b || branch_always(in.rd());
                if (in.lk()) {
                    if (not_calls_.contains(a)) break;  // reads the PC; execution continues
                    if (in_text(target)) f.calls.insert(target);
                    else f.escapes.push_back(a);
                    break;
                }
                if (auto t = branch_to(a, target)) work.push_back(*t);
                if (always) next = false;
                else f.leaders.insert(a + 4);
                break;
            }
            case Op::bclr:
                if (in.lk()) f.icalls.push_back(a);
                else if (branch_always(in.rd())) next = false;
                else f.leaders.insert(a + 4);
                break;
            case Op::bcctr:
                if (in.lk()) {
                    f.icalls.push_back(a);
                } else if (branch_always(in.rd())) {
                    JumpTable t;
                    if (resolve_table(start, bound, a, t)) {
                        for (uint32_t target : t.targets) {
                            f.leaders.insert(target);
                            work.push_back(target);
                        }
                        f.jtabs.push_back(std::move(t));
                    } else {
                        f.itails.push_back(a);
                        if (const auto g = guessed_.find(a); g != guessed_.end()) {
                            JumpTable cases = g->second;
                            std::erase_if(cases.targets, [&](uint32_t target) { return target <= start || target >= bound; });
                            for (uint32_t target : cases.targets) {
                                f.leaders.insert(target);
                                work.push_back(target);
                            }
                            f.guesses.push_back(std::move(cases));
                        }
                    }
                    next = false;
                } else {
                    f.itails.push_back(a);  // conditional branch through CTR
                    f.leaders.insert(a + 4);
                }
                break;
            default:
                if (is_terminator(in)) next = false;
                break;
            }
            if (!next) break;
            a += 4;
            if (a >= bound) {
                if (a < section->end() && starts_.contains(a)) f.falls_into = a;
                else f.bad.push_back(a - 4);  // runs off the end of its section
                break;
            }
        }
    }
    std::ranges::sort(f.insns);
    f.end = f.insns.empty() ? start : f.insns.back() + 4;

    // lis/addi (or lis/ori) pairs that build an address in text: callbacks,
    // thread entry points, function pointers stored at run time.
    for (uint32_t a : f.insns) {
        const Insn in = insn(a);
        if (!((in.op == Op::addi && in.ra() != 0) || in.op == Op::ori)) continue;
        const unsigned high_reg = in.op == Op::addi ? in.ra() : in.rd();
        std::optional<Insn> writer;
        for (uint32_t p = a; p > start && a - p < 64;) {
            p -= 4;
            const Insn h = insn(p);
            if (!h.valid() || is_terminator(h)) break;
            if (!writes_gpr(h, high_reg, not_calls_.contains(p))) continue;
            writer = h;
            break;
        }
        std::optional<uint32_t> base;
        if (writer) {
            if (writer->op == Op::addis && writer->ra() == 0) base = writer->uimm() << 16;
        } else if (in.op == Op::addi) {
            // CodeWarrior can hoist the lis out of a loop that uses the pointer.
            base = constant_reg(start, a, high_reg);
        }
        if (!base) continue;
        const uint32_t v = *base + (in.op == Op::addi ? static_cast<uint32_t>(in.simm()) : in.uimm());
        if (in_text(v)) f.imm_ptrs.push_back(v);
    }
    return r;
}

std::vector<bool> Cfg::owned_words() const {
    std::vector<bool> owned(decoded_.size(), false);
    for (const auto& [start, f] : funcs_)
        for (uint32_t a : f.insns) owned[(a - text_lo_) / 4] = true;
    return owned;
}

bool Cfg::inside_span(uint32_t a) const {
    auto it = funcs_.upper_bound(a);
    if (it == funcs_.begin()) return false;
    --it;
    return a > it->second.start && a < it->second.end;
}

bool Cfg::explore_all() {
    funcs_.clear();
    std::vector<std::tuple<uint32_t, uint32_t, uint32_t>> tails;  // (function, branch, target)
    std::vector<uint32_t> imms;
    for (const auto& [start, origin] : starts_) {
        Explored e = explore(start, bound_of(start));
        for (const auto& [from, target] : e.new_tails) tails.emplace_back(start, from, target);
        imms.insert(imms.end(), e.f.imm_ptrs.begin(), e.f.imm_ptrs.end());
        funcs_.emplace(start, std::move(e.f));
    }
    // A new start must not fall inside a function's span: CodeWarrior's
    // functions are contiguous, so that would be a label, not a function.
    // A tail call that can't become a start is an escape.
    const size_t before = starts_.size();
    // A tail call to a clean boundary inside another function's span means
    // that span was too long (it was explored before this start was known):
    // CodeWarrior never branches between functions except to an entry. Only
    // weakly seeded functions can't split another this way.
    for (const auto& [start, from, target] : tails) {
        const Function& f = funcs_.at(start);
        if (!inside_span(target) || f.origin == Origin::Entry || f.origin == Origin::Call ||
            f.origin == Origin::TailCall) {
            add_start(target, Origin::TailCall);
        } else {
            Function& g = funcs_.at(start);
            g.tails.erase(target);
            g.escapes.push_back(from);
        }
    }
    for (uint32_t v : imms)
        if (!starts_.contains(v) && clean_boundary(v) && !inside_span(v)) add_start(v, Origin::ImmPtr);
    return starts_.size() != before;
}

void Cfg::seed_data_pointers() {
    // Jump tables are runs of pointers into text too. Exclude the ones found
    // so far, and every one a linear scan of the code can prove: a function
    // reached only through a vtable hasn't been explored yet, and its switch
    // tables' entries must not become function starts.
    std::vector<std::pair<uint32_t, uint32_t>> tables;
    for (const auto& [start, f] : funcs_)
        for (const JumpTable& t : f.jtabs) tables.emplace_back(t.table, t.end());
    for (const auto& [at, t] : guessed_)
        for (const uint32_t a : t.entries) tables.emplace_back(a, a + 4);
    for (const DolSection* sec : text_)
        for (uint32_t a = sec->address; a < sec->end(); a += 4) {
            const Insn in = insn(a);
            if (in.op != Op::bcctr || in.lk() || !branch_always(in.rd())) continue;
            JumpTable t;
            if (resolve_table(prologue_before(sec->address, a), sec->end(), a, t) && t.proven)
                tables.emplace_back(t.table, t.end());
        }
    std::ranges::sort(tables);
    auto in_table = [&](uint32_t a) {
        auto it = std::ranges::upper_bound(tables, std::pair{a, UINT32_MAX});
        return it != tables.begin() && a < std::prev(it)->second;
    };
    for (const DolSection& s : dol_.sections) {
        if (s.text) continue;
        for (uint32_t a = (s.address + 3) & ~3u; a + 4 <= s.end(); a += 4) {
            const uint32_t v = dol_.u32(a);
            if (!in_text(v) || starts_.contains(v) || in_table(a)) continue;
            if (clean_boundary(v) && !inside_span(v)) add_start(v, Origin::DataPtr);
        }
    }
}

void Cfg::seed_gaps() {
    const std::vector<bool> owned = owned_words();
    for (const DolSection* s : text_) {
        bool after_boundary = true;  // the section start is a boundary
        for (uint32_t a = s->address; a < s->end(); a += 4) {
            const size_t i = (a - text_lo_) / 4;
            const Insn in = decoded_[i];
            if (owned[i]) {
                after_boundary = is_terminator(in);
                continue;
            }
            if (in.word == 0 || (in.word == kNop && after_boundary)) {  // padding, zero or nops
                after_boundary = true;
                continue;
            }
            // The first word of each run of unreached code, if it starts at
            // a boundary and isn't unreachable code inside a function. The
            // next round sees the new function's extent and seeds the rest.
            if (const uint32_t n = leftover_words(a)) {  // part of the previous function; ends in blr
                a += 4 * (n - 1);
                after_boundary = true;
                continue;
            }
            if (after_boundary && in.valid() && !starts_.contains(a) && !inside_span(a)) add_start(a, Origin::Gap);
            after_boundary = false;
        }
    }
}

// The net under resolve_table: a switch whose code has a shape it doesn't know was lifted as a tail
// call to a function pointer, and the game ended at the first case that isn't a function (medals on the
// PAL disc's game selection, issue #15). Here, once every function is known, the tables are looked for in
// the data and not in the code, so that it doesn't matter how the code comes to one: two words or more in
// a row that point into the same stretch of code (between two starts that code vouches for), one of them at
// least to a place that is no function's start, are a switch's cases. (A table of functions has no such
// word: every pointer in data to a place where a function may start has made one.) They go to the function
// before them that has a jump through an indexed load and no table for it. Its cases are lifted into it; a
// value that is none of them stays the indirect call it was, so nothing is lost where an entry is missed.
// A table of functions can still look like one, where a function in it was refused as a start: taken for
// cases, its functions would be no starts any more, and a call of one from elsewhere would end the game. So
// a word that points at a stack frame's set-up makes its whole run a table of functions; what data outside
// the runs points at stays a function, and no case lies past it; and cases that lead their function into
// what isn't code, or into the middle of another function, are none.
// `entries` holds the addresses of the table's words here, `targets` what they point to.
bool Cfg::guess_tables() {
    const auto weak = [](Origin o) { return o == Origin::DataPtr || o == Origin::Gap; };
    unread_.clear();
    std::map<uint32_t, std::vector<uint32_t>> owners;  // a function's start: its jumps
    std::vector<std::pair<uint32_t, uint32_t>> known;
    for (const auto& [start, f] : funcs_) {
        for (const JumpTable& t : f.jtabs) known.emplace_back(t.table, t.end());
        for (const uint32_t at : f.itails)
            if (indexed_jump(start, at)) owners[start].push_back(at);
    }
    if (owners.empty()) return false;
    std::ranges::sort(known);
    std::vector<uint32_t> strong;
    for (const auto& [a, o] : starts_)
        if (!weak(o)) strong.push_back(a);
    struct Run {
        std::vector<uint32_t> entries, targets;
        bool functions = false;
    };
    std::vector<Run> runs;
    std::set<uint32_t> cases, entries;
    std::vector<std::pair<uint32_t, uint32_t>> pointers;  // data's words that point at a weak start: (where, at what)
    for (const DolSection& s : dol_.sections) {
        if (s.text) continue;
        Run run;
        uint32_t stretch = 0;
        const auto finish = [&] {
            if (!run.functions && run.targets.size() >= 2 && std::ranges::any_of(run.targets, [&](uint32_t v) { return !starts_.contains(v); })) {
                cases.insert(run.targets.begin(), run.targets.end());
                entries.insert(run.entries.begin(), run.entries.end());
                runs.push_back(std::move(run));
            }
            run = {};
        };
        for (uint32_t a = (s.address + 3) & ~3u; a + 4 <= s.end(); a += 4) {
            const uint32_t v = dol_.u32(a);
            const auto after = std::ranges::upper_bound(strong, v);
            const auto table = std::ranges::upper_bound(known, std::pair{a, UINT32_MAX});
            const bool read = table != known.begin() && a < std::prev(table)->second;
            if (const auto at = starts_.find(v); !read && at != starts_.end() && weak(at->second)) pointers.emplace_back(a, v);
            if (!in_text(v) || !insn(v).valid() || after == strong.begin() || *std::prev(after) == v || read) {
                finish();
                continue;
            }
            if (*std::prev(after) != stretch) finish();
            stretch = *std::prev(after);
            run.entries.push_back(a), run.targets.push_back(v);
            run.functions |= sets_up_frame(v) && clean_boundary(v);
        }
        finish();
    }
    std::set<uint32_t> functions;  // weak starts that data outside the runs points at
    for (const auto& [a, v] : pointers)
        if (!entries.contains(a)) functions.insert(v);
    std::map<uint32_t, JumpTable> found;  // by function
    for (const Run& run : runs)
        for (size_t i = 0; i < run.targets.size(); ++i) {
            // (Each word by itself: the tables of two functions lie one behind the other.)
            const uint32_t target = run.targets[i];
            const uint32_t stretch = *std::prev(std::ranges::upper_bound(strong, target));
            auto owner = owners.lower_bound(target);
            // (A case that data made a start of isn't the function whose switch this is.)
            while (owner != owners.begin() && (--owner)->first > stretch && cases.contains(owner->first) && !functions.contains(owner->first)) {
            }
            if (owner == owners.end() || owner->first >= target || owner->first < stretch) continue;
            if (cases.contains(owner->first) && !functions.contains(owner->first)) continue;
            if (const auto next = functions.upper_bound(owner->first); next != functions.end() && *next <= target) continue;
            JumpTable& t = found[owner->first];
            if (!t.table) t.table = run.entries[i];
            t.entries.push_back(run.entries[i]), t.targets.push_back(target);
        }
    bool changed = false;
    for (const auto& [start, jumps] : owners) {
        const auto t = found.find(start);
        std::vector<std::pair<uint32_t, std::optional<JumpTable>>> before;
        bool more = false;
        uint32_t last = 0;
        if (t != found.end() && starts_.contains(start))  // (else a case of the one before, by now)
            for (const uint32_t at : jumps) {
                const auto had = guessed_.find(at);
                before.emplace_back(at, had == guessed_.end() ? std::nullopt : std::optional(had->second));
                JumpTable& g = guessed_[at];
                const size_t count = g.targets.size();
                if (!g.table) g.table = t->second.table;
                g.at = at;
                g.entries.insert(g.entries.end(), t->second.entries.begin(), t->second.entries.end());
                g.targets.insert(g.targets.end(), t->second.targets.begin(), t->second.targets.end());
                for (std::vector<uint32_t>* v : {&g.entries, &g.targets}) {
                    std::ranges::sort(*v);
                    v->erase(std::ranges::unique(*v).begin(), v->end());
                }
                more |= g.targets.size() != count;
                last = std::max(last, g.targets.back());
            }
        if (more) {
            // Functions are contiguous: what only a pointer or a gap made a start of, up to the last case, is this
            // function's code.
            std::vector<std::pair<uint32_t, Origin>> inside;
            for (auto s = starts_.upper_bound(start); s != starts_.end() && s->first <= last;) {
                if (weak(s->second)) inside.emplace_back(*s), s = starts_.erase(s);
                else ++s;
            }
            const Function& was = funcs_.at(start);
            const Function now = explore(start, bound_of(start)).f;
            if (now.bad.size() <= was.bad.size() && now.escapes.size() <= was.escapes.size()) {
                changed = true;
            } else {
                starts_.insert(inside.begin(), inside.end());
                for (auto& [at, had] : before) {
                    if (had) guessed_[at] = *std::move(had);
                    else guessed_.erase(at);
                }
            }
        }
        for (const uint32_t at : jumps)
            if (!guessed_.contains(at)) unread_.push_back(at);
    }
    return changed;
}

// Whether the bctr at `at` jumps to an address read by an index: a table's word (lwzx, or add and lwz).
bool Cfg::indexed_jump(uint32_t start, uint32_t at) const {
    if (!branch_always(insn(at).rd())) return false;
    enum { ToCtr, Load, Sum } want = ToCtr;
    unsigned r = 0;
    for (uint32_t p = at; p > start && at - p < 128;) {
        p -= 4;
        const Insn in = insn(p);
        if (!in.valid()) return false;
        if (want == ToCtr) {
            if (in.op == Op::mtspr && in.spr() == kCtr) r = in.rd(), want = Load;
        } else if (writes_gpr(in, r, not_calls_.contains(p))) {
            if (want == Sum) return in.op == Op::add;
            if (in.op == Op::lwzx) return true;
            if (in.op != Op::lwz) return false;
            r = in.ra(), want = Sum;
        }
    }
    return false;
}

void Cfg::validate() {
    for (;;) {
        std::vector<uint32_t> drop;
        for (const auto& [start, f] : funcs_)
            if (!f.bad.empty() && !strong(f.origin)) drop.push_back(start);
        if (drop.empty()) break;
        for (uint32_t a : drop) {
            starts_.erase(a);
            dropped_.insert(a);
            rejected_.push_back(a);
        }
        while (explore_all()) {
        }
    }
    suspects_.clear();
    for (const auto& [start, f] : funcs_) {
        for (uint32_t a : f.bad)
            suspects_.push_back({start, std::format("reaches {:08X}: {}", a,
                                                    insn(a).valid() ? "the end of its section" : "an invalid word")});
        for (uint32_t a : f.escapes)
            suspects_.push_back({start, std::format("branch at {:08X} to {:08X}, inside another function or not code", a,
                                                    insn(a).branch_target(a))});
        for (const JumpTable& t : f.jtabs)
            if (!t.proven)
                suspects_.push_back({start, std::format("jump table at {:08X} ({} entries from {:08X}) has no bound check",
                                                        t.at, t.entries.size(), t.table)});
    }
}

void Cfg::run() {
    if (text_.empty()) return;
    add_start(dol_.entry, Origin::Entry);
    for (uint32_t a = text_lo_; a < text_hi_; a += 4) {
        const Insn in = decoded_[(a - text_lo_) / 4];
        if ((in.op != Op::b && in.op != Op::bc) || !in.lk()) continue;
        const uint32_t target = in.branch_target(a);
        if (target == a + 4) not_calls_.insert(a);  // bl to the next instruction: the PC into LR
        else if (in_text(target)) add_start(target, Origin::Call);
    }
    while (explore_all()) {
    }
    for (;;) {
        const size_t before = starts_.size();
        seed_data_pointers();
        while (explore_all()) {
        }
        seed_gaps();
        while (explore_all()) {
        }
        if (starts_.size() != before) continue;
        if (!guess_tables()) break;
        while (explore_all()) {
        }
    }
    validate();
}

std::vector<Coverage> Cfg::coverage() const {
    const std::vector<bool> owned = owned_words();
    // Every address reached code or data could transfer control to: direct
    // branch and call targets in reached code, and pointers into text stored
    // in data. (A branch in unreached code can't make its target reachable.)
    std::set<uint32_t> referenced;
    for (uint32_t a = text_lo_; a < text_hi_; a += 4) {
        const Insn in = decoded_[(a - text_lo_) / 4];
        if ((in.op == Op::b || in.op == Op::bc) && owned[(a - text_lo_) / 4]) referenced.insert(in.branch_target(a));
    }
    for (const DolSection& s : dol_.sections) {
        if (s.text) continue;
        for (uint32_t a = (s.address + 3) & ~3u; a + 4 <= s.end(); a += 4)
            if (const uint32_t v = dol_.u32(a); in_text(v)) referenced.insert(v);
    }
    auto padding = [](const Insn& in) { return in.word == 0 || in.word == 0x60000000u; };  // zero, nop

    std::vector<Coverage> out;
    for (const DolSection* s : text_) {
        Coverage c{s->name(), s->address, s->end(), 0, 0, 0, 0, {}};
        for (uint32_t a = s->address; a < s->end();) {
            const size_t i = (a - text_lo_) / 4;
            if (owned[i]) {
                ++c.code;
                a += 4;
                continue;
            }
            if (padding(decoded_[i])) {
                ++c.padding;
                a += 4;
                continue;
            }
            // A run of unreached, non-padding words.
            uint32_t b = a;
            bool targeted = false;
            while (b < s->end() && !owned[(b - text_lo_) / 4] && !padding(decoded_[(b - text_lo_) / 4])) {
                targeted |= referenced.contains(b);
                b += 4;
            }
            const uint32_t words = (b - a) / 4;
            uint32_t before = a;  // the last word before the run that isn't padding
            while (before > s->address && padding(insn(before - 4))) before -= 4;
            const bool dead = !targeted && ((before > s->address && is_terminator(insn(before - 4)) && inside_span(a)) ||
                                            leftover_words(a) == words);
            if (dead) {
                c.dead += words;
            } else {
                c.unknown += words;
                c.unknown_spans.emplace_back(a, b);
            }
            a = b;
        }
        out.push_back(std::move(c));
    }
    return out;
}

std::string Cfg::summary() const {
    std::map<Origin, size_t> by_origin;
    size_t insns = 0, proven = 0, heuristic = 0, icalls = 0, itails = 0, falls = 0, tails = 0;
    for (const auto& [start, f] : funcs_) {
        ++by_origin[f.origin];
        insns += f.insns.size();
        icalls += f.icalls.size();
        itails += f.itails.size();
        tails += f.tails.size();
        falls += f.falls_into != 0;
        for (const JumpTable& t : f.jtabs) ++(t.proven ? proven : heuristic);
    }
    std::string s = std::format("{} functions:", funcs_.size());
    for (const auto& [o, n] : by_origin) s += std::format(" {} {},", n, origin_name(o));
    s.back() = '\n';
    s += std::format("{} reachable instructions; {} jump tables ({} proven, {} heuristic); "
                     "{} indirect calls; {} indirect tail calls; {} tail calls; {} fall into the next function\n",
                     insns, proven + heuristic, proven, heuristic, icalls, itails, tails, falls);
    if (!guessed_.empty()) s += std::format("{} switches known only by their tables' entries\n", guessed_.size());
    if (!unread_.empty()) s += std::format("{} indexed jumps without a switch's table\n", unread_.size());
    s += std::format("{} suspects, {} rejected starts\n", suspects_.size(), rejected_.size());
    for (const Coverage& c : coverage()) {
        const uint64_t words = c.code + c.padding + c.dead + c.unknown;
        s += std::format("{} {:08X}-{:08X}: code {} ({}), padding {}, dead {}, unknown {} in {} spans\n", c.section, c.lo,
                         c.hi, c.code, percent(c.code, words, 2), c.padding, c.dead, c.unknown, c.unknown_spans.size());
    }
    return s;
}

std::string Cfg::to_json() const {
    std::string j = "{\n  \"functions\": [\n";
    size_t n = 0;
    for (const auto& [start, f] : funcs_) {
        j += std::format("    {{\"start\": \"0x{:08X}\", \"end\": \"0x{:08X}\", \"origin\": \"{}\", \"instructions\": {}",
                         f.start, f.end, origin_name(f.origin), f.insns.size());
        auto list = [&](const char* name, const auto& v) {
            if (v.empty()) return;
            j += std::format(", \"{}\": [", name);
            bool first = true;
            for (uint32_t a : v) {
                j += std::format("{}\"0x{:08X}\"", first ? "" : ", ", a);
                first = false;
            }
            j += ']';
        };
        list("calls", f.calls);
        list("tails", f.tails);
        list("indirect_calls", f.icalls);
        list("indirect_tails", f.itails);
        if (f.falls_into) j += std::format(", \"falls_into\": \"0x{:08X}\"", f.falls_into);
        if (!f.jtabs.empty()) {
            j += ", \"jump_tables\": [";
            for (size_t k = 0; k < f.jtabs.size(); ++k) {
                const JumpTable& t = f.jtabs[k];
                j += std::format("{}{{\"at\": \"0x{:08X}\", \"table\": \"0x{:08X}\", \"entries\": {}, \"proven\": {}}}",
                                 k ? ", " : "", t.at, t.table, t.entries.size(), t.proven);
            }
            j += ']';
        }
        j += std::format("}}{}\n", ++n < funcs_.size() ? "," : "");
    }
    j += "  ],\n  \"suspects\": [\n";
    for (size_t k = 0; k < suspects_.size(); ++k)
        j += std::format("    {{\"function\": \"0x{:08X}\", \"why\": \"{}\"}}{}\n", suspects_[k].start, suspects_[k].why,
                         k + 1 < suspects_.size() ? "," : "");
    j += "  ]\n}\n";
    return j;
}

}  // namespace qilin
