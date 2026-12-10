/* reconcile_test.cpp — range-based set reconciliation, and the atoms it ranges over.
 *
 * Three claims, each a measurement:
 *
 *   1. EXACT. Two peers that exchange range messages until neither has anything to
 *      say know precisely what each lacks — no more, no less — for sets of any size
 *      and any difference.
 *   2. CHEAP. The bytes scale with what differs, not with what exists: a one-item
 *      difference in 100,000 ids costs a few kilobytes, not 3.2 MB.
 *   3. SAFE. A message is checked whole before it is believed, and no message can
 *      make answering it cost more than one pass over the set.
 *
 * And for atoms: a document is exactly its atom set, so a delta is a set difference
 * and the join is a union.
 */
#include "voidpalabra/reconcile.hpp"
#include "voidpalabra/crdt/atoms.hpp"
#include "voidpalabra/replica.hpp"
#include "voidpalabra/canonical.hpp"

#include "cJSON.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace voidpalabra;
using namespace voidpalabra::reconcile;

namespace {

int g_checks = 0;
std::vector<std::string> g_failures;
const char* g_current = "";

void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) g_failures.push_back(std::string(g_current) + ": " + what);
}

Id random_id(std::mt19937_64& rng) {
    Id id(kIdSize, '\0');
    for (std::size_t i = 0; i < kIdSize; i += 8) {
        std::uint64_t v = rng();
        for (int k = 0; k < 8; ++k) id[i + k] = static_cast<char>((v >> (8 * k)) & 0xFF);
    }
    return id;
}

struct Pair {
    std::vector<Id> common, only_a, only_b;
    Set a, b;
};

Pair make_pair(std::mt19937_64& rng, std::size_t common, std::size_t only_a, std::size_t only_b) {
    Pair p;
    for (std::size_t i = 0; i < common; ++i) p.common.push_back(random_id(rng));
    for (std::size_t i = 0; i < only_a; ++i) p.only_a.push_back(random_id(rng));
    for (std::size_t i = 0; i < only_b; ++i) p.only_b.push_back(random_id(rng));
    std::vector<Id> a = p.common, b = p.common;
    a.insert(a.end(), p.only_a.begin(), p.only_a.end());
    b.insert(b.end(), p.only_b.begin(), p.only_b.end());
    p.a = Set(a);
    p.b = Set(b);
    return p;
}

struct Run {
    std::set<Id> a_learned_missing;  // a's need + b's have: what a lacks
    std::set<Id> b_learned_missing;
    std::size_t bytes = 0;
    int messages = 0;
    bool finished = false;
};

/* a opens; the two answer each other until a message says nothing. Every message
 * goes through the wire encoding, so the decoder is exercised on every honest
 * message too. `drop` drops a message with that probability, after which a opens
 * again, as a session's resend timer would. */
Run exchange(const Set& a, const Set& b, const Config& cfg = {}, double drop = 0.0,
             unsigned seed = 1, int max_messages = 10000) {
    Run r;
    std::mt19937 rng(seed);
    std::string wire = encode(open(a));
    bool to_b = true;
    while (r.messages < max_messages) {
        ++r.messages;
        r.bytes += wire.size();
        if (drop > 0 && std::uniform_real_distribution<double>(0, 1)(rng) < drop) {
            wire = encode(open(a));  // lost: start again from the top
            to_b = true;
            continue;
        }
        Message in;
        std::string why;
        if (!decode(wire, in, Limits{}, &why)) {
            g_failures.push_back(std::string(g_current) + ": an honest message was refused: " + why);
            return r;
        }
        Outcome o = respond(to_b ? b : a, in, cfg);
        auto& mine = to_b ? r.b_learned_missing : r.a_learned_missing;
        auto& theirs = to_b ? r.a_learned_missing : r.b_learned_missing;
        mine.insert(o.need.begin(), o.need.end());
        theirs.insert(o.have.begin(), o.have.end());
        if (!o.reply.says_anything()) {
            r.finished = true;
            return r;
        }
        wire = encode(o.reply);
        to_b = !to_b;
    }
    return r;
}

std::set<Id> as_set(const std::vector<Id>& v) { return std::set<Id>(v.begin(), v.end()); }

/* As a session does: exchange, move what was found, and open again while the sets
 * still differ (an exchange that deferred ranges for want of budget ends early). */
struct Converged {
    Set a, b;
    std::size_t bytes = 0;
    int messages = 0;
    int exchanges = 0;
    bool every_exchange_ended = true;
};

Converged converge(Set a, Set b, const Config& cfg = {}, int max_exchanges = 2000) {
    Converged c;
    while (a.digest() != b.digest() && c.exchanges < max_exchanges) {
        ++c.exchanges;
        Run r = exchange(a, b, cfg, 0.0, 1, 10000);
        c.bytes += r.bytes;
        c.messages += r.messages;
        c.every_exchange_ended = c.every_exchange_ended && r.finished;
        std::vector<Id> na = a.ids(), nb = b.ids();
        na.insert(na.end(), r.a_learned_missing.begin(), r.a_learned_missing.end());
        nb.insert(nb.end(), r.b_learned_missing.begin(), r.b_learned_missing.end());
        a = Set(na);
        b = Set(nb);
    }
    c.a = std::move(a);
    c.b = std::move(b);
    return c;
}

/* ── exact ───────────────────────────────────────────────────────────────── */

void reconciliation_finds_exactly_the_difference() {
    g_current = "reconciliation_finds_exactly_the_difference";
    std::mt19937_64 rng(11);
    struct Case { std::size_t common, a, b; };
    const Case cases[] = {{0, 0, 0}, {0, 5, 0}, {0, 0, 5}, {1, 0, 0}, {100, 0, 0}, {100, 1, 0},
                          {100, 0, 1}, {1000, 7, 13}, {5000, 300, 0}, {0, 2000, 2000},
                          {20000, 1, 1}, {20000, 2500, 2500}};
    for (const Case& c : cases) {
        Pair p = make_pair(rng, c.common, c.a, c.b);
        Run r = exchange(p.a, p.b);
        std::string label = std::to_string(c.common) + "/" + std::to_string(c.a) + "/" + std::to_string(c.b);
        check(r.finished, "the exchange ends: " + label);
        check(r.a_learned_missing == as_set(p.only_b), "a learns exactly what it lacks: " + label);
        check(r.b_learned_missing == as_set(p.only_a), "b learns exactly what it lacks: " + label);
    }
}

void equal_sets_agree_in_one_message() {
    g_current = "equal_sets_agree_in_one_message";
    std::mt19937_64 rng(12);
    Pair p = make_pair(rng, 50000, 0, 0);
    Outcome o = respond(p.b, open(p.a));
    check(o.agreed && !o.reply.says_anything(), "one fingerprint settles 50,000 ids");
    check(p.a.digest() == p.b.digest(), "and the digests name the sets");
    check(encode(open(p.a)).size() < 64, "in under 64 bytes");
}

/* ── cheap ───────────────────────────────────────────────────────────────── */

void bytes_scale_with_the_difference_not_the_set() {
    g_current = "bytes_scale_with_the_difference_not_the_set";
    std::mt19937_64 rng(13);
    const std::size_t n = 50000;
    std::printf("  ids     differ  exchanges  messages  bytes    (the whole list: %zu bytes)\n", n * kIdSize);
    for (std::size_t d : {1u, 10u, 100u, 1000u}) {
        Pair p = make_pair(rng, n, d, 0);
        Converged c = converge(p.a, p.b);
        std::printf("  %zu  %6zu  %9d  %8d  %7zu\n", n, d, c.exchanges, c.messages, c.bytes);
        check(c.every_exchange_ended && c.a.digest() == c.b.digest() && c.b.size() == n + d,
              "converges at " + std::to_string(d));
        /* About a kilobyte and a half per difference, and never more than listing
         * the differing ids would cost plus the descent to find them. */
        check(c.bytes < 2048 + d * 1536, "bytes bounded by the difference at " + std::to_string(d));
    }
    Pair one = make_pair(rng, n, 1, 0);
    check(exchange(one.a, one.b).messages <= 8, "a single difference is found in a handful of messages");
}

/* ── interruptible ───────────────────────────────────────────────────────── */

void a_lost_message_is_repaired_by_starting_again() {
    g_current = "a_lost_message_is_repaired_by_starting_again";
    std::mt19937_64 rng(14);
    Pair p = make_pair(rng, 3000, 40, 60);
    int finished = 0;
    for (unsigned seed = 1; seed <= 20; ++seed) {
        Run r = exchange(p.a, p.b, Config{}, 0.3, seed);
        if (r.finished && r.a_learned_missing == as_set(p.only_b) && r.b_learned_missing == as_set(p.only_a))
            ++finished;
    }
    check(finished == 20, std::to_string(finished) + " of 20 lossy runs found the whole difference");
}

/* ── striping ────────────────────────────────────────────────────────────── */

void stripes_divide_the_work_and_cover_the_space() {
    g_current = "stripes_divide_the_work_and_cover_the_space";
    std::vector<Id> two = stripes(2);
    check(two.size() == 1 && static_cast<unsigned char>(two[0][0]) == 0x80 &&
              two[0].substr(1) == std::string(kIdSize - 1, '\0'),
          "two stripes split at 0x80 00 ... 00");
    std::vector<Id> three = stripes(3);
    check(three.size() == 2 && three[0] < three[1], "three stripes: two ascending boundaries");
    check(static_cast<unsigned char>(three[0][0]) == 0x55 && static_cast<unsigned char>(three[1][0]) == 0xaa,
          "at a third and two thirds");

    /* A member who was away bootstraps from three seeders at once: each is asked for
     * one stripe. Together they deliver everything it lacks, and each delivers only
     * from its own stripe. */
    std::mt19937_64 rng(15);
    Pair p = make_pair(rng, 2000, 0, 900);  // a was away; b (every seeder) holds 900 more
    std::set<Id> learned;
    std::vector<std::size_t> per_stripe;
    for (std::size_t s = 0; s < 3; ++s) {
        Id lo = s == 0 ? Id() : three[s - 1];
        Id hi = s == 2 ? Id() : three[s];
        std::string wire = encode(open_range(p.a, lo, hi, s == 2));
        std::size_t got = 0;
        for (int m = 0; m < 50; ++m) {
            Message in;
            check(decode(wire, in), "a stripe's messages decode");
            Outcome o = respond(m % 2 == 0 ? p.b : p.a, in);
            for (const Id& x : (m % 2 == 0 ? o.have : o.need)) {
                learned.insert(x);
                ++got;
                check((lo.empty() || x >= lo) && (s == 2 || x < hi), "only from its own stripe");
            }
            if (!o.reply.says_anything()) break;
            wire = encode(o.reply);
        }
        per_stripe.push_back(got);
    }
    check(learned == as_set(p.only_b), "three stripes together deliver the whole difference");
    for (std::size_t g : per_stripe) check(g > 200 && g < 400, "and each about a third: " + std::to_string(g));
}

/* ── safe ────────────────────────────────────────────────────────────────── */

void a_budget_bounds_every_reply_and_the_peer_still_makes_progress() {
    g_current = "a_budget_bounds_every_reply_and_the_peer_still_makes_progress";
    std::mt19937_64 rng(16);
    Pair p = make_pair(rng, 1500, 200, 200);
    Config tight;
    tight.max_parts = 8;
    tight.max_ids = 40;
    /* With a budget this small most of the difference is deferred, so an exchange
     * ends with work left over. Then, as a session does, the items found move and a
     * new exchange opens; it must get there, and never loop within an exchange. */
    Converged c = converge(p.a, p.b, tight);
    check(c.every_exchange_ended, "every exchange under a tiny budget ends");
    check(c.a.digest() == c.b.digest(), "and repeated exchanges converge (" + std::to_string(c.exchanges) + " exchanges)");
    std::set<Id> want = as_set(p.common);
    want.insert(p.only_a.begin(), p.only_a.end());
    want.insert(p.only_b.begin(), p.only_b.end());
    check(as_set(c.a.ids()) == want, "on exactly the union");

    Message big;
    for (int i = 0; i < 100; ++i) {
        Part q;
        q.mode = Part::Mode::fingerprint;
        q.fingerprint = std::string(kFingerprintSize, 'x');
        q.to_end = false;
        q.upper = random_id(rng);
        big.parts.push_back(q);
    }
    std::sort(big.parts.begin(), big.parts.end(), [](const Part& x, const Part& y) { return x.upper < y.upper; });
    big.parts.push_back(Part{});
    Outcome o = respond(p.a, big, tight);
    check(o.reply.parts.size() <= tight.max_parts, "a reply never grows past the budget");
    check(o.deferred, "and says what it deferred");
    std::size_t ids = 0;
    for (const Part& q : o.reply.parts) ids += q.ids.size();
    check(ids <= tight.max_ids, "nor lists more ids than the budget");
}

void a_bad_message_is_refused_whole() {
    g_current = "a_bad_message_is_refused_whole";
    std::mt19937_64 rng(17);
    Id x = random_id(rng), y = random_id(rng);
    if (y < x) std::swap(x, y);
    auto u32 = [](std::uint32_t v) {
        std::string s;
        for (int k = 0; k < 4; ++k) s.push_back(static_cast<char>((v >> (8 * k)) & 0xFF));
        return s;
    };
    const std::string V = std::string(1, '\x01');
    const std::string X = std::string(1, '\x20') + x, Y = std::string(1, '\x20') + y;
    struct Bad { const char* what; std::string bytes; };
    const Bad bad[] = {
        {"empty", ""},
        {"wrong version", std::string(1, '\x02') + u32(1) + std::string("\x00\x01", 2)},
        {"no parts", V + u32(0)},
        {"a part count the bytes cannot hold", V + u32(1000000) + std::string("\x00\x01", 2)},
        {"truncated", V + u32(2) + std::string("\x00\x00", 2)},
        {"unknown mode", V + u32(1) + std::string("\x07\x01", 2)},
        {"unknown flags", V + u32(1) + std::string("\x00\x03", 2)},
        {"to_end in the middle", V + u32(2) + std::string("\x00\x01", 2) + std::string("\x00\x01", 2)},
        {"the last not to_end", V + u32(1) + std::string("\x00\x00", 2) + X},
        {"bounds descending", V + u32(3) + std::string("\x00\x00", 2) + Y + std::string("\x00\x00", 2) + X +
                                  std::string("\x00\x01", 2)},
        {"bounds equal", V + u32(3) + std::string("\x00\x00", 2) + X + std::string("\x00\x00", 2) + X +
                             std::string("\x00\x01", 2)},
        {"ids unsorted", V + u32(1) + std::string("\x02\x01", 2) + u32(2) + y + x},
        {"ids repeated", V + u32(1) + std::string("\x02\x01", 2) + u32(2) + x + x},
        {"an id above its range", V + u32(2) + std::string("\x02\x00", 2) + X + u32(1) + y +
                                      std::string("\x00\x01", 2)},
        {"an id below its range", V + u32(2) + std::string("\x00\x00", 2) + Y + std::string("\x02\x01", 2) +
                                      u32(1) + x},
        {"an id count the bytes cannot hold", V + u32(1) + std::string("\x02\x01", 2) + u32(4000000)},
        {"a bound of no bytes", V + u32(2) + std::string("\x00\x00\x00", 3) + std::string("\x00\x01", 2)},
        {"a bound longer than an id", V + u32(2) + std::string("\x00\x00\x21", 3) + std::string(33, 'z') +
                                          std::string("\x00\x01", 2)},
        {"a truncated fingerprint", V + u32(1) + std::string("\x01\x01", 2) + "short"},
        {"bytes after the end", V + u32(1) + std::string("\x00\x01", 2) + "!"},
    };
    for (const Bad& b : bad) {
        Message m;
        check(!decode(b.bytes, m), std::string("refused: ") + b.what);
    }
    Limits few;
    few.max_ids = 1;
    Message m;
    check(!decode(V + u32(1) + std::string("\x02\x01", 2) + u32(2) + x + y, m, few), "refused: past max_ids");
    few = Limits{};
    few.max_parts = 1;
    check(!decode(V + u32(2) + std::string("\x00\x00", 2) + X + std::string("\x00\x01", 2), m, few),
          "refused: past max_parts");

    /* Random bytes, and random corruptions of a real message: never a crash, and
     * whatever decodes re-encodes to the same bytes. */
    Pair p = make_pair(rng, 500, 30, 30);
    std::string real = encode(respond(p.b, open(p.a)).reply);
    std::mt19937 r32(5);
    int decoded = 0;
    for (int i = 0; i < 4000; ++i) {
        std::string s = real;
        int flips = 1 + static_cast<int>(r32() % 4);
        for (int k = 0; k < flips && !s.empty(); ++k) s[r32() % s.size()] = static_cast<char>(r32());
        if (i % 3 == 0) s.resize(r32() % (s.size() + 1));
        Message q;
        if (decode(s, q)) {
            ++decoded;
            check(encode(q) == s, "what decodes re-encodes to the same bytes");
            (void)respond(p.a, q);
        }
    }
    check(decoded > 0, "some corruptions still decode (fingerprints and ids are opaque)");
}

/* ── atoms ───────────────────────────────────────────────────────────────── */

struct Device {
    Replica replica;
    explicit Device(const std::string& id) { Replica::create(id, replica); }
    void observe(const std::string& text) {
        cJSON* s = cJSON_Parse(text.c_str());
        Replica::Observed o = replica.observe(s);
        if (!o.ok) g_failures.push_back("observe: " + o.error);
        cJSON_Delete(s);
    }
};

std::string doc_json(const std::string& runes, const std::string& glyphs = "") {
    return "{\"mantles\":[{\"id\":\"m\",\"name\":\"notes\",\"tags\":{\"color\":\"red\"},\"runes\":[" + runes +
           "],\"layout\":{\"edges\":[]}}]" + (glyphs.empty() ? "" : ",\"glyphs\":" + glyphs) + "}";
}

std::string rune(const std::string& id, const std::string& body, const std::string& tags = "") {
    return "{\"spirit\":{\"id\":\"" + id + "\",\"name\":\"" + id + "\"},\"glyph\":\"text\",\"content\":{\"body\":\"" +
           body + "\"}" + (tags.empty() ? "" : ",\"tags\":[" + tags + "]") + "}";
}

std::set<Id> ids_of(const Atoms& a) {
    std::set<Id> s;
    for (const auto& kv : a) s.insert(kv.first);
    return s;
}

void a_document_is_its_atoms() {
    g_current = "a_document_is_its_atoms";
    Device a("atoms-device-A-0001"), b("atoms-device-B-0001");
    a.observe(doc_json(rune("x", "one", "\"t1\"") + "," + rune("y", "two"),
                       "{\"text\":{\"kind\":\"record\",\"fields\":{\"body\":\"string\"}}}"));
    b.replica.merge(a.replica.doc());
    a.observe(doc_json(rune("x", "one edited", "\"t1\",\"t2\"")));  // y deleted, x edited, tag added
    b.observe(doc_json(rune("x", "one", "\"t1\"") + "," + rune("y", "two") + "," + rune("z", "three")));

    Atoms aa = atoms_of(a.replica.doc()), ba = atoms_of(b.replica.doc());
    check(aa.size() > 10, "a non-trivial document has many atoms (" + std::to_string(aa.size()) + ")");

    for (const auto& kv : aa) check(atom_id(kv.second) == kv.first, "every atom is named by its id");

    /* Recomposed, a document is the same state: same atoms, valid, and the same
     * thing when flattened. */
    std::vector<const Atom*> all;
    for (const auto& kv : aa) all.push_back(&kv.second);
    Doc again = compose(all);
    std::string why;
    check(validate(again, &why), "a recomposed document validates: " + why);
    check(ids_of(atoms_of(again)) == ids_of(aa), "and has exactly the same atoms");
    check(version_name(flatten(again).root) == version_name(a.replica.flatten().root), "and shows the same state");

    /* The join is the union of atoms. */
    Doc j = join(a.replica.doc(), b.replica.doc());
    std::set<Id> u = ids_of(aa);
    for (const auto& kv : ba) u.insert(kv.first);
    check(ids_of(atoms_of(j)) == u, "atoms(a ⊔ b) = atoms(a) ∪ atoms(b)");

    /* And a delta is the difference: merging only what b holds and a lacks leaves a
     * holding the join. */
    std::vector<const Atom*> delta;
    for (const auto& kv : ba)
        if (!aa.count(kv.first)) delta.push_back(&kv.second);
    Doc d = compose(delta);
    check(validate(d, &why), "a delta validates: " + why);
    Replica copy;
    check(a.replica.fork("atoms-device-C-0001", copy), "fork for the check");
    check(copy.merge(d, &why) == MergeResult::ok, "a delta merges: " + why);
    check(ids_of(atoms_of(copy.doc())) == u, "and the delta alone brings a to the join");
    check(version_name(copy.flatten().root) == version_name(flatten(j).root), "showing what the join shows");
    check(d.root && atoms_of(d).size() == delta.size(), "the delta carries only what differs");
    check(atoms_of(d).size() < ba.size(), "which is less than the whole of b");
}

void atoms_reconcile_two_replicas() {
    g_current = "atoms_reconcile_two_replicas";
    Device a("atoms-device-A-0002"), b("atoms-device-B-0002");
    std::string runes;
    for (int i = 0; i < 400; ++i)
        runes += (i ? "," : "") + rune("r" + std::to_string(i), "body " + std::to_string(i));
    a.observe(doc_json(runes));
    b.replica.merge(a.replica.doc());
    a.observe(doc_json(runes + "," + rune("new", "only on a")));

    Atoms aa = atoms_of(a.replica.doc()), ba = atoms_of(b.replica.doc());
    Run r = exchange(id_set(aa), id_set(ba));
    check(r.finished, "the exchange ends");
    check(r.a_learned_missing.empty(), "a lacks nothing");
    std::vector<const Atom*> send;
    for (const Id& x : r.b_learned_missing) send.push_back(&aa.at(x));
    Doc d = compose(send);
    char* text = cJSON_PrintUnformatted(d.root);
    std::size_t delta_bytes = std::strlen(text);
    cJSON_free(text);
    char* whole = cJSON_PrintUnformatted(a.replica.doc().root);
    std::size_t doc_bytes = std::strlen(whole);
    cJSON_free(whole);
    std::printf("  one rune added to 400: %zu atoms differ; delta %zu bytes + %zu bytes of ranges, whole document %zu bytes\n",
                send.size(), delta_bytes, r.bytes, doc_bytes);
    check(delta_bytes + r.bytes < doc_bytes / 10, "a one-rune change costs under a tenth of the document");
    check(b.replica.merge(d) == MergeResult::ok, "b merges the delta");
    check(id_set(atoms_of(b.replica.doc())).digest() == id_set(aa).digest(), "and holds a's state exactly");
}

}  // namespace

void timed(const char* name, void (*f)()) {
    auto t0 = std::chrono::steady_clock::now();
    f();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  [%lld ms] %s\n", static_cast<long long>(ms), name);
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    timed("reconciliation_finds_exactly_the_difference", reconciliation_finds_exactly_the_difference);
    timed("equal_sets_agree_in_one_message", equal_sets_agree_in_one_message);
    timed("bytes_scale_with_the_difference_not_the_set", bytes_scale_with_the_difference_not_the_set);
    timed("a_lost_message_is_repaired_by_starting_again", a_lost_message_is_repaired_by_starting_again);
    timed("stripes_divide_the_work_and_cover_the_space", stripes_divide_the_work_and_cover_the_space);
    timed("a_budget_bounds_every_reply_and_the_peer_still_makes_progress", a_budget_bounds_every_reply_and_the_peer_still_makes_progress);
    timed("a_bad_message_is_refused_whole", a_bad_message_is_refused_whole);
    timed("a_document_is_its_atoms", a_document_is_its_atoms);
    timed("atoms_reconcile_two_replicas", atoms_reconcile_two_replicas);

    std::printf("reconcile: %d checks", g_checks);
    if (g_failures.empty()) {
        std::printf(", all passed\n");
        return 0;
    }
    std::printf(", %d FAILED\n", static_cast<int>(g_failures.size()));
    for (const std::string& f : g_failures) std::printf("  - %s\n", f.c_str());
    return 1;
}
