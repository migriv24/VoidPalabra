/* reconcile.cpp — see include/voidpalabra/reconcile.hpp. */
#include "voidpalabra/reconcile.hpp"

#include "voidpalabra/canonical.hpp"

#include <algorithm>
#include <cstring>

namespace voidpalabra {
namespace reconcile {

namespace {

const char kHeader[] = "voidpalabra/range/1";  // with its NUL: domain separation

void put_u32(std::string& out, std::uint32_t v) {
    for (int k = 0; k < 4; ++k) out.push_back(static_cast<char>((v >> (8 * k)) & 0xFF));
}

bool get_u32(const std::string& in, std::size_t& at, std::uint32_t& v) {
    if (in.size() - at < 4) return false;
    v = 0;
    for (int k = 0; k < 4; ++k)
        v |= static_cast<std::uint32_t>(static_cast<unsigned char>(in[at + k])) << (8 * k);
    at += 4;
    return true;
}

bool fail(std::string* why, const char* w) {
    if (why) *why = w;
    return false;
}

}  // namespace

/* ── the set ─────────────────────────────────────────────────────────────── */

Set::Set(std::vector<Id> ids) {
    ids.erase(std::remove_if(ids.begin(), ids.end(), [](const Id& i) { return i.size() != kIdSize; }),
              ids.end());
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    ids_ = std::move(ids);
}

bool Set::contains(const Id& id) const { return std::binary_search(ids_.begin(), ids_.end(), id); }

std::pair<std::size_t, std::size_t> Set::span(const Id& lo, const Id& hi, bool hi_end) const {
    auto first = lo.empty() ? ids_.begin() : std::lower_bound(ids_.begin(), ids_.end(), lo);
    auto last = hi_end ? ids_.end() : std::lower_bound(first, ids_.end(), hi);
    return {static_cast<std::size_t>(first - ids_.begin()), static_cast<std::size_t>(last - ids_.begin())};
}

std::string Set::fingerprint(std::size_t first, std::size_t last) const {
    std::string buf(kHeader, sizeof kHeader);  // includes the terminating NUL
    put_u32(buf, static_cast<std::uint32_t>(last - first));
    buf.reserve(buf.size() + (last - first) * kIdSize);
    for (std::size_t i = first; i < last; ++i) buf += ids_[i];
    Digest d = sha256(buf);
    return std::string(reinterpret_cast<const char*>(d.data()), d.size());
}

/* ── messages ────────────────────────────────────────────────────────────── */

bool Message::says_anything() const {
    return std::any_of(parts.begin(), parts.end(), [](const Part& p) { return p.mode != Part::Mode::skip; });
}

bool is_open(const Message& m) {
    return m.parts.size() == 1 && m.parts[0].to_end && m.parts[0].mode == Part::Mode::fingerprint;
}

Message open(const Set& mine) {
    Message m;
    Part p;
    p.mode = Part::Mode::fingerprint;
    p.fingerprint = mine.digest().substr(0, kFingerprintSize);
    m.parts.push_back(std::move(p));
    return m;
}

Message open_range(const Set& mine, const Id& lo, const Id& hi, bool hi_end) {
    Message m;
    if (!lo.empty()) {
        Part below;
        below.to_end = false;
        below.upper = lo;
        m.parts.push_back(std::move(below));
    }
    auto [f, l] = mine.span(lo, hi, hi_end);
    Part p;
    p.mode = Part::Mode::fingerprint;
    p.fingerprint = mine.fingerprint(f, l).substr(0, kFingerprintSize);
    p.to_end = hi_end;
    if (!hi_end) p.upper = hi;
    m.parts.push_back(std::move(p));
    if (!hi_end) m.parts.push_back(Part{});  // a to-end skip closes the message
    return m;
}

std::vector<Id> stripes(std::size_t k) {
    std::vector<Id> out;
    if (k < 2) return out;
    /* Boundary i is floor(i * 2^256 / k): long division of i * 2^256 by k, a byte
     * at a time. Exact for any k that fits in 32 bits. */
    for (std::size_t i = 1; i < k; ++i) {
        Id b(kIdSize, '\0');
        std::uint64_t rem = i;  // i * 2^256 / k: the numerator's leading "digit" is i
        for (std::size_t byte = 0; byte < kIdSize; ++byte) {
            rem <<= 8;
            b[byte] = static_cast<char>(rem / k);
            rem %= k;
        }
        out.push_back(std::move(b));
    }
    return out;
}

/* ── answering ───────────────────────────────────────────────────────────── */

namespace {

void append(Message& m, Part p) {
    /* Adjacent skips say nothing more than one skip ending where the last ends. */
    if (p.mode == Part::Mode::skip && !m.parts.empty() && m.parts.back().mode == Part::Mode::skip) {
        m.parts.back().to_end = p.to_end;
        m.parts.back().upper = std::move(p.upper);
        return;
    }
    m.parts.push_back(std::move(p));
}

/* The shortest prefix of `next` that sorts above `prev` (prev < next). As a bound it
 * puts `prev` below and `next` at or above it, which is all a split needs, in a few
 * bytes rather than 32: ids are hashes, so two neighbours in a set of n usually part
 * within the first log256(n) + 1 bytes. */
Id separator(const Id& prev, const Id& next) {
    std::size_t i = 0;
    while (i < next.size() && i < prev.size() && prev[i] == next[i]) ++i;
    return next.substr(0, i + 1);
}

Part bounded(Part::Mode mode, const Part& like) {
    Part p;
    p.mode = mode;
    p.to_end = like.to_end;
    p.upper = like.upper;
    return p;
}

}  // namespace

Outcome respond(const Set& mine, const Message& in, const Config& config) {
    Outcome out;
    const std::size_t branch = std::max<std::size_t>(config.branch, 2);
    const std::size_t list_below = std::max<std::size_t>(config.list_below, 1);
    const std::size_t max_parts = std::max<std::size_t>(config.max_parts, 3);
    std::size_t ids_left = config.max_ids;
    Id lo;  // empty: the bottom of the space
    for (std::size_t i = 0; i < in.parts.size(); ++i) {
        const Part& part = in.parts[i];
        const bool last_part = i + 1 == in.parts.size();
        auto [first, last] = mine.span(lo, part.upper, part.to_end);
        const std::size_t count = last - first;
        /* May the reply grow by `n` parts? One part is always held back, for a skip
         * that may still have to close the message, until the last incoming part. */
        auto room = [&](std::size_t n) {
            return out.reply.parts.size() + n + (last_part ? 0 : 1) <= max_parts;
        };
        lo = part.upper;

        if (part.mode == Part::Mode::skip) {
            append(out.reply, bounded(Part::Mode::skip, part));
            continue;
        }

        if (part.mode == Part::Mode::ids) {
            out.agreed = false;
            /* Both sides of this range are now known here: theirs (listed) and mine.
             * Nothing goes back about it but the items themselves. */
            const auto& theirs = part.ids;
            auto m = mine.ids().begin() + static_cast<std::ptrdiff_t>(first);
            auto m_end = mine.ids().begin() + static_cast<std::ptrdiff_t>(last);
            auto t = theirs.begin();
            while (m != m_end || t != theirs.end()) {
                if (t == theirs.end() || (m != m_end && *m < *t)) out.have.push_back(*m++);
                else if (m == m_end || *t < *m) out.need.push_back(*t++);
                else { ++m; ++t; }
            }
            append(out.reply, bounded(Part::Mode::skip, part));
            continue;
        }

        /* A fingerprint. */
        std::string here = mine.fingerprint(first, last).substr(0, kFingerprintSize);
        if (here == part.fingerprint) {
            append(out.reply, bounded(Part::Mode::skip, part));
            continue;
        }
        out.agreed = false;

        if (count <= list_below && count <= ids_left && room(1)) {
            Part p = bounded(Part::Mode::ids, part);
            p.ids.assign(mine.ids().begin() + static_cast<std::ptrdiff_t>(first),
                         mine.ids().begin() + static_cast<std::ptrdiff_t>(last));
            ids_left -= count;
            append(out.reply, std::move(p));
            continue;
        }

        /* Split MY ids in the range into runs of equal count. The sub-ranges partition
         * the range: the first starts where it starts, the last ends where it ends,
         * and every inner boundary is one of my ids, so each sub-range holds strictly
         * fewer of mine than the range. The peer, splitting by ITS ids in turn,
         * shrinks its own count the same way; that is why the exchange ends. */
        std::size_t ways = std::min(branch, count);
        while (ways >= 2 && !room(ways)) --ways;
        if (ways < 2) {
            /* Out of budget. The range is DEFERRED: answered as a skip, so this
             * exchange ends without it and the next opening finds it again. Never
             * echoed back whole — two sides out of budget would bounce it forever. */
            out.deferred = true;
            append(out.reply, bounded(Part::Mode::skip, part));
            continue;
        }
        for (std::size_t k = 0; k < ways; ++k) {
            std::size_t a = first + count * k / ways;
            std::size_t b = first + count * (k + 1) / ways;
            Part p;
            p.mode = Part::Mode::fingerprint;
            p.fingerprint = mine.fingerprint(a, b).substr(0, kFingerprintSize);
            if (k + 1 == ways) {
                p.to_end = part.to_end;
                p.upper = part.upper;
            } else {
                p.to_end = false;
                p.upper = separator(mine.ids()[b - 1], mine.ids()[b]);
            }
            append(out.reply, std::move(p));
        }
    }
    return out;
}

/* ── bytes ───────────────────────────────────────────────────────────────── */

std::string encode(const Message& m) {
    std::string out;
    out.push_back(1);
    put_u32(out, static_cast<std::uint32_t>(m.parts.size()));
    for (const Part& p : m.parts) {
        out.push_back(static_cast<char>(p.mode));
        out.push_back(static_cast<char>(p.to_end ? 1 : 0));
        if (!p.to_end) {
            out.push_back(static_cast<char>(p.upper.size()));
            out += p.upper;
        }
        if (p.mode == Part::Mode::fingerprint) out += p.fingerprint;
        if (p.mode == Part::Mode::ids) {
            put_u32(out, static_cast<std::uint32_t>(p.ids.size()));
            for (const Id& id : p.ids) out += id;
        }
    }
    return out;
}

bool decode(const std::string& in, Message& out, const Limits& limits, std::string* why) {
    std::size_t at = 0;
    if (in.empty() || in[0] != 1) return fail(why, "not a version-1 range message");
    at = 1;
    std::uint32_t n = 0;
    if (!get_u32(in, at, n)) return fail(why, "truncated part count");
    if (n == 0) return fail(why, "a message with no parts");
    if (n > limits.max_parts) return fail(why, "more parts than max_parts");
    /* Every part is at least two bytes; a count the bytes cannot hold is a lie, and
     * believing it would reserve memory for it. */
    if (n > (in.size() - at) / 2) return fail(why, "more parts than the message holds");

    Message m;
    m.parts.reserve(n);
    std::size_t listed = 0;
    Id lo;
    for (std::uint32_t i = 0; i < n; ++i) {
        if (in.size() - at < 2) return fail(why, "truncated part");
        Part p;
        unsigned char mode = static_cast<unsigned char>(in[at]);
        unsigned char flags = static_cast<unsigned char>(in[at + 1]);
        at += 2;
        if (mode > 2) return fail(why, "unknown part mode");
        if (flags > 1) return fail(why, "unknown part flags");
        p.mode = static_cast<Part::Mode>(mode);
        p.to_end = flags == 1;
        if (p.to_end != (i + 1 == n)) return fail(why, "only the last part, and always the last, runs to the end");
        if (!p.to_end) {
            if (in.size() - at < 1) return fail(why, "truncated bound");
            std::size_t len = static_cast<unsigned char>(in[at++]);
            if (len == 0 || len > kIdSize) return fail(why, "a bound of 1 to 32 bytes");
            if (in.size() - at < len) return fail(why, "truncated bound");
            p.upper = in.substr(at, len);
            at += len;
            /* `lo` starts empty, the bottom of the space, below every 32-byte id. */
            if (p.upper <= lo) return fail(why, "bounds are not strictly ascending");
        }
        if (p.mode == Part::Mode::fingerprint) {
            if (in.size() - at < kFingerprintSize) return fail(why, "truncated fingerprint");
            p.fingerprint = in.substr(at, kFingerprintSize);
            at += kFingerprintSize;
        } else if (p.mode == Part::Mode::ids) {
            std::uint32_t c = 0;
            if (!get_u32(in, at, c)) return fail(why, "truncated id count");
            if (c > limits.max_ids - std::min(listed, limits.max_ids)) return fail(why, "more ids than max_ids");
            if (c > (in.size() - at) / kIdSize) return fail(why, "more ids than the message holds");
            listed += c;
            p.ids.reserve(c);
            for (std::uint32_t k = 0; k < c; ++k) {
                Id id = in.substr(at, kIdSize);
                at += kIdSize;
                if (!p.ids.empty() && id <= p.ids.back()) return fail(why, "ids not sorted and unique");
                if (!lo.empty() && id < lo) return fail(why, "an id below its range");
                if (!p.to_end && id >= p.upper) return fail(why, "an id above its range");
                p.ids.push_back(std::move(id));
            }
        }
        if (!p.to_end) lo = p.upper;
        m.parts.push_back(std::move(p));
    }
    if (at != in.size()) return fail(why, "bytes after the last part");
    out = std::move(m);
    return true;
}

}  // namespace reconcile
}  // namespace voidpalabra
