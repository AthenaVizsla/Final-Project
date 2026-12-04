// tests/final/test_final.cpp — YOUR TEST SUITE (spec §8).
//
// You need at least 20 tests. The 8 examples below are given and count:
//   Memory  (4): heap, lru, bst, ctx
//   Policy  (2): pol x2
//   Skills  (2): graph, index
// Write at least 12 more of your own, covering the list in spec §8.
// Name tests <area>_<what> with the areas heap, lru, bst, ctx, pol, graph,
// index, so the summary groups them.
//
//   ./build/test_final              run everything
//   ./build/test_final lru_         only tests whose names start with lru_
//   ./build/test_final =lru_evicts_least_recently_used    one test, exactly
//   ./build/test_final --list       list test names
//
// If a sanitizer error (ASan/UBSan) aborts the run, the tests after it do
// not run: rerun the failing test alone with =its_name and read the FIRST
// stack frame that is in your own file.
//
// CHECK_EQ(a, b) prints both values when it fails (vectors too), so prefer
// it over CHECK(a == b).
//
// Helpers you can use (tests/test_helpers.h): TempDir, write_text,
// write_skill, FixedPolicy, ScriptedConfirmer, LinesInput, StringOutput,
// parse_ok, args1. ManualClock is in policy/policy.h.

#include "../mini_test.h"
#include "../test_helpers.h"

#include "memory/context_builder.h"
#include "memory/memory_index.h"
#include "memory/memory_store.h"
#include "policy/policies.h"
#include "policy/policy_chain.h"
#include "skills/dep_graph.h"
#include "skills/skill_catalog.h"
#include "skills/skill_index.h"
#include "util/lru_cache.h"
#include "util/min_heap.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <algorithm>
#include <random>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <stdexcept>


// =========================================================================
// Memory — 4 examples
// =========================================================================

// Example 1 (heap): items come back smallest first, duplicates included.
TEST(heap_pops_in_order) {
    MinHeap<int> h;
    for (int x : {5, 1, 4, 1, 3}) h.push(x);
    CHECK_EQ(h.size(), std::size_t{5});
    CHECK_EQ(h.top(), 1);
    std::vector<int> got;
    while (!h.empty()) got.push_back(h.pop());
    CHECK_EQ(got, (std::vector<int>{1, 1, 3, 4, 5}));
}

// Example 2 (lru): the least recently USED entry is evicted, and get()
// counts as a use.
TEST(lru_evicts_least_recently_used) {
    LruCache<std::string, int> c(2);
    c.put("a", 1);
    c.put("b", 2);
    REQUIRE(c.get("a") != nullptr);   // "a" is now the most recent
    c.put("c", 3);                    // full: "b" must go
    CHECK(c.contains("a"));
    CHECK(!c.contains("b"));
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<std::string>{"c", "a"}));
    CHECK_EQ(c.stats().evictions, std::size_t{1});
}

// Example 3 (bst): removing a node with two children keeps the tree sorted,
// keeps every other record, and lowers size() by exactly one.
TEST(bst_remove_two_children) {
    MemoryIndex t;
    for (std::uint64_t id : {50, 30, 70, 60, 80}) REQUIRE(t.insert(MemoryRecord{id, "m" + std::to_string(id)}));
    REQUIRE(t.remove(70));
    std::vector<std::uint64_t> ids;
    t.for_each_in_order([&](const MemoryRecord& r) { ids.push_back(r.id); });
    CHECK_EQ(ids, (std::vector<std::uint64_t>{30, 50, 60, 80}));
    CHECK(t.find(70) == nullptr);
    REQUIRE(t.find(80) != nullptr);
    CHECK_EQ(t.find(80)->text, std::string("m80"));
    CHECK_EQ(t.size(), std::size_t{4});
}

// Example 4 (ctx): the worked example in spec §4.4.
TEST(ctx_spec_example) {
    std::vector<ContextItem> items{
        {Role::System, 10, false},     // 0  protected
        {Role::User, 10, false},       // 1
        {Role::Assistant, 10, false},  // 2  dropped 3rd (oldest assistant)
        {Role::Tool, 10, false},       // 3  dropped 1st
        {Role::Assistant, 10, false},  // 4
        {Role::Tool, 10, false},       // 5  dropped 2nd
        {Role::User, 10, false},       // 6  recent: protected
        {Role::Assistant, 10, false}}; // 7  recent: protected
    ContextPlan p = select_context(items, 50, 2);
    CHECK_EQ(p.keep, (std::vector<std::size_t>{0, 1, 4, 6, 7}));
    CHECK_EQ(p.total_tokens, std::size_t{50});
    CHECK(!p.over_budget);
}

// =========================================================================
// Policy — 2 examples
// =========================================================================

// Example 5 (pol): the sliding window. A request exactly `window` seconds
// after an allowed one no longer counts it.
TEST(pol_rate_limit_window_boundary) {
    ManualClock clock(100);
    RateLimitPolicy p(2, 10.0, clock);   // at most 2 per 10 s
    CommandRequest req;
    req.program = "ls";
    CHECK(p.evaluate(req).kind == Decision::Kind::Allow);   // t = 100
    clock.advance(1);
    CHECK(p.evaluate(req).kind == Decision::Kind::Allow);   // t = 101
    clock.advance(1);
    CHECK(p.evaluate(req).kind == Decision::Kind::Deny);    // t = 102: two in the window
    clock.advance(8);
    CHECK(p.evaluate(req).kind == Decision::Kind::Allow);   // t = 110: 100 has left (110 - 100 = 10)
    CHECK(p.tracked() <= 2u);
}

// Example 6 (pol): first Deny wins and later policies are not asked; with no
// Deny, the FIRST Ask is returned unchanged.
TEST(pol_chain_first_deny_stops_first_ask_wins) {
    auto ask1 = std::make_unique<FixedPolicy>(Decision::Kind::Ask, "ask1");
    auto ask2 = std::make_unique<FixedPolicy>(Decision::Kind::Ask, "ask2");
    PolicyChain chain;
    REQUIRE(chain.add(std::make_unique<FixedPolicy>(Decision::Kind::Allow, "ok")));
    REQUIRE(chain.add(std::move(ask1)));
    REQUIRE(chain.add(std::move(ask2)));
    CommandRequest req;
    req.program = "git";
    Decision d = chain.evaluate(req);
    CHECK(d.kind == Decision::Kind::Ask);
    CHECK_EQ(d.policy, std::string("ask1"));

    auto deny = std::make_unique<FixedPolicy>(Decision::Kind::Deny, "no");
    auto after = std::make_unique<FixedPolicy>(Decision::Kind::Allow, "after");
    FixedPolicy* after_ptr = after.get();   // still valid: the chain owns it now
    REQUIRE(chain.add(std::move(deny)));
    REQUIRE(chain.add(std::move(after)));
    d = chain.evaluate(req);
    CHECK(d.kind == Decision::Kind::Deny);
    CHECK_EQ(d.policy, std::string("no"));
    CHECK_EQ(after_ptr->calls, 0);     // never evaluated: the chain stopped at the Deny
}

// =========================================================================
// Skills — 2 examples
// =========================================================================

// Example 7 (graph): post-order load order, and a cycle message that lists
// only the nodes still on the DFS path (b is already finished).
TEST(graph_order_and_cycle_message) {
    DepGraph g;
    for (const char* n : {"a", "b", "c", "d"}) g.add_node(n);
    g.add_edge("a", "b");   // a requires b
    g.add_edge("a", "c");
    g.add_edge("b", "d");
    g.add_edge("c", "d");   // diamond: d is reached twice, but it is not a cycle
    std::vector<std::string> order;
    std::string error;
    REQUIRE(g.order_from("a", &order, &error));
    CHECK_EQ(order, (std::vector<std::string>{"d", "b", "c", "a"}));

    g.add_edge("c", "a");   // now a -> c -> a is a cycle
    CHECK(!g.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("cycle: a -> c -> a"));
}

// Example 8 (index): rank by number of distinct query words; ties go to the
// smaller doc id.
TEST(index_ranking_and_ties) {
    SkillIndex ix;
    ix.add(0, "format numbers");
    ix.add(1, "csv report with table and numbers");
    ix.add(2, "table format");
    ix.add(3, "unrelated");
    CHECK_EQ(ix.search("csv table numbers", 10), (std::vector<std::size_t>{1, 0, 2}));
    CHECK_EQ(ix.search("format table", 1), (std::vector<std::size_t>{2}));
    REQUIRE(ix.postings("numbers") != nullptr);
    CHECK_EQ(*ix.postings("numbers"), (std::vector<std::size_t>{0, 1}));
}

// =========================================================================
// Your tests (at least 12 more). Spec §8 lists what they must cover.
// =========================================================================


// Heap tests
TEST(heap_empty_throws_and_clear){
    MinHeap<int> h;
    CHECK(h.empty());
    CHECK_THROWS(h.top(), std::out_of_range);
    CHECK_THROWS(h.pop(), std::out_of_range);
    h.push(3);
    h.clear();
    CHECK(h.empty());
    CHECK_THROWS(h.pop(), std::out_of_range);
}

TEST(heap_custom_comparator_max_heap){
    MinHeap<int, std::greater<int>> h;
    for (int x : {2, 9, 4, 9, 1}){
        h.push(x);
    }
    std::vector<int> got;
    while (!h.empty()){
        got.push_back(h.pop());
    }
    CHECK_EQ(got, (std::vector<int>{9,9,4,2,1}));
}

TEST(heap_top_k_edge_cases){
    std::vector<int> v{5, 1, 9, 3, 7};
    CHECK_EQ(top_k(v, 2), (std::vector<int>{9, 7}));
    CHECK_EQ(top_k(v, 0), (std::vector<int>{}));
    CHECK_EQ(top_k(v, 5), (std::vector<int>{9, 7, 5, 3, 1}));
    CHECK_EQ(top_k(v, 50), (std::vector<int>{9, 7, 5, 3, 1}));   // k > n
    CHECK_EQ(top_k(std::vector<int>{}, 3), (std::vector<int>{}));
    auto greater = [](int a, int b) { return a > b; };
    CHECK_EQ(top_k(v, 2, greater), (std::vector<int>{1, 3}));
}

TEST(heap_top_k_matches_full_sort_and_timing) {
    std::mt19937 rng(12345);
    std::vector<int> v(100000);
    for (int& x : v) x = static_cast<int>(rng() % 1000000);

    using clock = std::chrono::steady_clock;
    auto t0 = clock::now();
    std::vector<int> got = top_k(v, 10);
    auto t1 = clock::now();
    std::vector<int> sorted = v;
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    auto t2 = clock::now();
    sorted.resize(10);
    CHECK_EQ(got, sorted);

    double ms_heap = std::chrono::duration<double, std::milli>(t1 - t0).count();
    double ms_sort = std::chrono::duration<double, std::milli>(t2 - t1).count();
    std::printf("    [timing] n=100000 k=10: top_k %.3f ms, std::sort %.3f ms\n", ms_heap, ms_sort);
}

TEST(heap_top_k_counts_comparisons) {
    std::mt19937 rng(7);
    std::vector<int> v(10000);
    for (int& x : v) x = static_cast<int>(rng());
    std::size_t cmp = 0;
    auto less = [&cmp](int a, int b) { ++cmp; return a < b; };
    top_k(v, 5, less);
    CHECK(cmp < 10000u * 6);   
}

// lru
TEST(lru_put_existing_updates_without_evicting) {
    LruCache<std::string, int> c(2);
    c.put("a", 1);
    c.put("b", 2);
    c.put("a", 10);                                   // update + refresh
    CHECK_EQ(c.size(), std::size_t{2});
    CHECK_EQ(c.stats().evictions, std::size_t{0});
    CHECK_EQ(c.stats().hits + c.stats().misses, std::size_t{0});
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<std::string>{"a", "b"}));
    REQUIRE(c.get("a") != nullptr);
    CHECK_EQ(*c.get("a"), 10);
}

TEST(lru_capacity_zero_and_one) {
    LruCache<int, int> z(0);
    z.put(1, 1);
    CHECK_EQ(z.size(), std::size_t{0});
    CHECK(z.get(1) == nullptr);
    CHECK_EQ(z.stats().misses, std::size_t{1});

    LruCache<int, int> o(1);
    o.put(1, 10);
    o.put(2, 20);                                     // evicts 1
    CHECK(!o.contains(1));
    CHECK(o.contains(2));
    CHECK_EQ(o.stats().evictions, std::size_t{1});
    CHECK_EQ(o.keys_mru_to_lru(), (std::vector<int>{2}));
    CHECK(o.erase(2));
    CHECK_EQ(o.size(), std::size_t{0});
    o.put(3, 30);                                     // list is reusable after emptying
    CHECK_EQ(o.keys_mru_to_lru(), (std::vector<int>{3}));
}

TEST(lru_erase_head_middle_tail) {
    LruCache<int, int> c(5);
    for (int i = 1; i <= 5; ++i) c.put(i, i);         // MRU..LRU: 5 4 3 2 1
    CHECK(c.erase(5));                                // head
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<int>{4, 3, 2, 1}));
    CHECK(c.erase(3));                                // middle
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<int>{4, 2, 1}));
    CHECK(c.erase(1));                                // tail
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<int>{4, 2}));
    CHECK(!c.erase(99));
    c.put(7, 7);
    c.put(8, 8);
    c.put(9, 9);                                      // full (5) after this; tail still valid
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<int>{9, 8, 7, 4, 2}));
    c.put(10, 10);                                    // evicts 2
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<int>{10, 9, 8, 7, 4}));
}

TEST(lru_stats_contains_clear) {
    LruCache<int, int> c(2);
    c.put(1, 1);
    c.put(2, 2);
    CHECK(c.get(1) != nullptr);        // hit
    CHECK(c.get(3) == nullptr);        // miss
    CHECK(c.contains(2));              // no effect on stats or recency
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<int>{1, 2}));
    c.put(3, 3);                       // evicts 2
    auto st = c.stats();
    CHECK_EQ(st.hits, std::size_t{1});
    CHECK_EQ(st.misses, std::size_t{1});
    CHECK_EQ(st.evictions, std::size_t{1});
    c.clear();
    CHECK_EQ(c.size(), std::size_t{0});
    CHECK_EQ(c.stats().hits, std::size_t{1});   // stats kept
    c.put(5, 5);
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<int>{5}));
}

TEST(lru_matches_reference_model) {
    // Compare against a naive vector-based model on random operations.
    std::mt19937 rng(99);
    const std::size_t cap = 8;
    LruCache<int, int> c(cap);
    std::vector<std::pair<int, int>> model;   // front = MRU
    for (int step = 0; step < 20000; ++step) {
        int key = static_cast<int>(rng() % 20);
        if (rng() % 2 == 0) {
            const int* got = c.get(key);
            auto it = model.begin();
            while (it != model.end() && it->first != key) ++it;
            if (it == model.end()) {
                CHECK(got == nullptr);
            } else {
                REQUIRE(got != nullptr);
                CHECK_EQ(*got, it->second);
                auto e = *it; model.erase(it); model.insert(model.begin(), e);
            }
        } else {
            c.put(key, step);
            auto it = model.begin();
            while (it != model.end() && it->first != key) ++it;
            if (it != model.end()) model.erase(it);
            else if (model.size() == cap) model.pop_back();
            model.insert(model.begin(), {key, step});
        }
    }
    std::vector<int> keys;
    for (auto& kv : model) keys.push_back(kv.first);
    CHECK_EQ(c.keys_mru_to_lru(), keys);
}

// bst 

static std::size_t avl_max_height(std::uint64_t n) {
    double bound = 1.4405 * std::log2(static_cast<double>(n) + 2.0) - 0.3277;
    return static_cast<std::size_t>(std::floor(bound + 1e-9));
}

TEST(bst_remove_leaf_one_child_and_root) {
    MemoryIndex t;
    for (std::uint64_t id : {50, 30, 70, 20, 40, 60, 80, 75}) REQUIRE(t.insert(MemoryRecord{id, "x"}));
    CHECK_EQ(t.size(), std::size_t{8});
    CHECK(t.remove(20));                    // leaf
    CHECK(t.remove(80));                    // one child (75)
    CHECK(t.find(75) != nullptr);
    CHECK(t.remove(50));                    // root with two children
    CHECK(!t.remove(50));                   // already gone
    CHECK(!t.remove(999));
    std::vector<std::uint64_t> ids;
    t.for_each_in_order([&](const MemoryRecord& r) { ids.push_back(r.id); });
    CHECK_EQ(ids, (std::vector<std::uint64_t>{30, 40, 60, 70, 75}));
    CHECK_EQ(t.size(), std::size_t{5});
    for (std::uint64_t id : {30, 40, 60, 70, 75}) CHECK(t.remove(id));   // empty it through the root
    CHECK_EQ(t.size(), std::size_t{0});
    CHECK_EQ(t.height(), std::size_t{0});
    CHECK(t.insert(MemoryRecord{1, "again"}));
}

TEST(bst_successor_with_right_child_keeps_subtree) {
    // Removing 10: successor is 12, which has a right child 13.
    MemoryIndex t;
    for (std::uint64_t id : {10, 5, 20, 12, 25, 13}) REQUIRE(t.insert(MemoryRecord{id, "x"}));
    CHECK(t.remove(10));
    for (std::uint64_t id : {5, 12, 13, 20, 25}) CHECK(t.find(id) != nullptr);
    CHECK(t.find(10) == nullptr);
    CHECK_EQ(t.size(), std::size_t{5});
}

TEST(bst_duplicate_rejected_and_height_by_hand) {
    MemoryIndex t;
    CHECK_EQ(t.height(), std::size_t{0});
    REQUIRE(t.insert(MemoryRecord{2, "two"}));
    CHECK_EQ(t.height(), std::size_t{1});
    CHECK(!t.insert(MemoryRecord{2, "other"}));
    CHECK_EQ(t.find(2)->text, std::string("two"));
    CHECK_EQ(t.size(), std::size_t{1});
    t.insert(MemoryRecord{1, "a"});
    t.insert(MemoryRecord{3, "b"});
    CHECK_EQ(t.height(), std::size_t{2});     // root 2 with children 1 and 3
    t.insert(MemoryRecord{4, "c"});           // 3 -> 4 -> 5 becomes a right chain
    t.insert(MemoryRecord{5, "d"});
    CHECK_EQ(t.height(), std::size_t{3});
}

TEST(bst_sequential_vs_shuffled_height_and_random_ops) {
    const std::uint64_t n = 1000;
    MemoryIndex seq;
    for (std::uint64_t i = 1; i <= n; ++i) seq.insert(MemoryRecord{i, "x"});
    std::vector<std::uint64_t> ids(n);
    for (std::uint64_t i = 0; i < n; ++i) ids[i] = i + 1;
    std::mt19937 rng(2024);
    std::shuffle(ids.begin(), ids.end(), rng);
    MemoryIndex shuf;
    for (std::uint64_t id : ids) shuf.insert(MemoryRecord{id, "x"});
    CHECK(seq.height() <= avl_max_height(n));         // a plain BST would give 1000
    CHECK(shuf.height() <= avl_max_height(n));
    std::printf("    [height] n=%llu sequential: %zu, shuffled: %zu\n",
                static_cast<unsigned long long>(n), seq.height(), shuf.height());

    // 5,000 sequential ids still work (find, remove, destructor).
    MemoryIndex big;
    for (std::uint64_t i = 1; i <= 5000; ++i) REQUIRE(big.insert(MemoryRecord{i, "x"}));
    CHECK(big.height() <= avl_max_height(5000));       // a plain BST would give 5000
    CHECK(big.find(5000) != nullptr);
    CHECK(big.remove(1));
    CHECK(big.remove(2500));
    CHECK_EQ(big.size(), std::size_t{4998});

    // Random inserts/removes checked against a plain vector model.
    MemoryIndex t;
    std::vector<bool> present(200, false);
    for (int step = 0; step < 6000; ++step) {
        std::uint64_t id = rng() % 200;
        if (rng() % 2 == 0) {
            CHECK_EQ(t.insert(MemoryRecord{id, "x"}), !present[id]);
            present[id] = true;
        } else {
            CHECK_EQ(t.remove(id), static_cast<bool>(present[id]));
            present[id] = false;
        }
    }
    std::vector<std::uint64_t> want, got;
    for (std::uint64_t i = 0; i < 200; ++i) if (present[i]) want.push_back(i);
    t.for_each_in_order([&](const MemoryRecord& r) { got.push_back(r.id); });
    CHECK_EQ(got, want);
    CHECK_EQ(t.size(), want.size());
}

// context
TEST(ctx_pinned_system_recent_survive_and_over_budget) {
    std::vector<ContextItem> items{
        {Role::System, 10, false},     // 0
        {Role::Tool, 10, true},        // 1 pinned
        {Role::Tool, 10, false},       // 2 droppable
        {Role::User, 10, false},       // 3 droppable
        {Role::Assistant, 10, false}}; // 4 recent
    ContextPlan p = select_context(items, 20, 1);
    CHECK_EQ(p.keep, (std::vector<std::size_t>{0, 1, 4}));
    CHECK_EQ(p.total_tokens, std::size_t{30});
    CHECK(p.over_budget);              // protected items alone exceed 20

    ContextPlan all = select_context(items, 1000, 1);
    CHECK_EQ(all.keep, (std::vector<std::size_t>{0, 1, 2, 3, 4}));
    CHECK(!all.over_budget);

    ContextPlan huge_recent = select_context(items, 10, 99);   // keep_recent > size
    CHECK_EQ(huge_recent.keep.size(), std::size_t{5});
    CHECK(huge_recent.over_budget);

    CHECK(select_context({}, 0, 4).keep.empty());
}

TEST(ctx_drop_order_tool_then_assistant_then_user_oldest_first) {
    std::vector<ContextItem> items{
        {Role::User, 10, false},       // 0
        {Role::Assistant, 10, false},  // 1
        {Role::Tool, 10, false},       // 2
        {Role::User, 10, false},       // 3
        {Role::Tool, 10, false},       // 4
        {Role::Assistant, 10, false}}; // 5 recent
    // Total 60. Budget 30 -> drop 3 items: tool 2, tool 4, assistant 1.
    ContextPlan p = select_context(items, 30, 1);
    CHECK_EQ(p.keep, (std::vector<std::size_t>{0, 3, 5}));
    // Budget 20 -> also drops user 0.
    p = select_context(items, 20, 1);
    CHECK_EQ(p.keep, (std::vector<std::size_t>{3, 5}));
    CHECK(!p.over_budget);
}
// policy
namespace {
CommandRequest make_req(const std::string& prog, std::vector<std::string> args = {}) {
    CommandRequest r;
    r.program = prog;
    r.args = std::move(args);
    return r;
}
}  // namespace

TEST(pol_allowlist_exact_match_only) {
    AllowlistPolicy p({"ls", "cat"});
    Decision a = p.evaluate(make_req("ls", {"-l"}));
    CHECK(a.kind == Decision::Kind::Allow);
    CHECK_EQ(a.policy, std::string("allowlist"));
    CHECK(!a.reason.empty());
    Decision d = p.evaluate(make_req("rm"));
    CHECK(d.kind == Decision::Kind::Deny);
    CHECK_EQ(d.policy, std::string("allowlist"));
    CHECK(!d.reason.empty());
    CHECK(p.evaluate(make_req("lsx")).kind == Decision::Kind::Deny);      // not a prefix match
    CHECK(p.evaluate(make_req("LS")).kind == Decision::Kind::Deny);       // case-sensitive
    CHECK(p.evaluate(make_req("")).kind == Decision::Kind::Deny);
    CHECK(AllowlistPolicy({}).evaluate(make_req("ls")).kind == Decision::Kind::Deny);
}

TEST(pol_patterns_substring_and_empty_pattern) {
    ArgumentPatternPolicy p({";", "rm -rf", ""});            // "" must be ignored
    CHECK(p.evaluate(make_req("cat", {"a;", "rm", "b"})).kind == Decision::Kind::Deny);
    Decision d = p.evaluate(make_req("rm", {"-rf", "/"}));    // spans program and args
    CHECK(d.kind == Decision::Kind::Deny);
    CHECK_EQ(d.policy, std::string("patterns"));
    CHECK(!d.reason.empty());
    Decision a = p.evaluate(make_req("ls", {"-l", "src"}));
    CHECK(a.kind == Decision::Kind::Allow);
    CHECK_EQ(a.policy, std::string("patterns"));
    CHECK(ArgumentPatternPolicy({}).evaluate(make_req("anything")).kind == Decision::Kind::Allow);
    // The start of the line is index 0: it must still be found.
    CHECK(ArgumentPatternPolicy({"sudo"}).evaluate(make_req("sudo", {"ls"})).kind == Decision::Kind::Deny);
}

TEST(pol_confirm_asks_only_for_listed) {
    ConfirmPolicy p({"git", "make"});
    Decision a = p.evaluate(make_req("git", {"status"}));
    CHECK(a.kind == Decision::Kind::Ask);
    CHECK_EQ(a.policy, std::string("confirm"));
    CHECK(!a.reason.empty());
    CHECK(p.evaluate(make_req("make")).kind == Decision::Kind::Ask);
    Decision o = p.evaluate(make_req("ls"));
    CHECK(o.kind == Decision::Kind::Allow);
    CHECK(!o.reason.empty());
}

TEST(pol_rate_limit_zero_denies_and_does_not_record_denials) {
    ManualClock clock(0);
    RateLimitPolicy zero(0, 10.0, clock);
    for (int i = 0; i < 3; ++i) {
        Decision d = zero.evaluate(make_req("ls"));
        CHECK(d.kind == Decision::Kind::Deny);
        CHECK_EQ(d.policy, std::string("ratelimit"));
    }
    CHECK_EQ(zero.tracked(), std::size_t{0});

    // Denied requests are NOT recorded: they must not extend the block.
    RateLimitPolicy p(1, 10.0, clock);
    CHECK(p.evaluate(make_req("ls")).kind == Decision::Kind::Allow);    // t = 0
    clock.advance(5);
    CHECK(p.evaluate(make_req("ls")).kind == Decision::Kind::Deny);     // t = 5 (not recorded)
    clock.advance(5);
    CHECK(p.evaluate(make_req("ls")).kind == Decision::Kind::Allow);   // t = 10: 0 left, 5 never counted
    CHECK_EQ(p.tracked(), std::size_t{1});
}

TEST(pol_rate_limit_just_inside_window_and_bounded_memory) {
    ManualClock clock(100);
    RateLimitPolicy p(2, 10.0, clock);
    CHECK(p.evaluate(make_req("ls")).kind == Decision::Kind::Allow);   // t = 100
    clock.advance(9);
    CHECK(p.evaluate(make_req("ls")).kind == Decision::Kind::Allow);   // t = 109
    clock.advance(0);
    CHECK(p.evaluate(make_req("ls")).kind == Decision::Kind::Deny);    // t = 109: 100 is 9 s old, inside

    // Memory stays O(max) over a long run of requests.
    ManualClock c2(0);
    RateLimitPolicy q(3, 5.0, c2);
    std::size_t peak = 0;
    for (int i = 0; i < 10000; ++i) {
        q.evaluate(make_req("ls"));
        c2.advance(1);
        peak = std::max(peak, q.tracked());
    }
    CHECK(peak <= 3u);
}

TEST(pol_chain_empty_and_null_child) {
    PolicyChain chain;
    Decision d = chain.evaluate(make_req("ls"));
    CHECK(d.kind == Decision::Kind::Deny);                 // deny by default
    CHECK_EQ(d.policy, std::string("chain"));
    CHECK(!d.reason.empty());
    CHECK(!chain.add(nullptr));
    CHECK_EQ(chain.size(), std::size_t{0});
    CHECK(chain.add(std::make_unique<FixedPolicy>(Decision::Kind::Allow, "ok")));
    CHECK_EQ(chain.size(), std::size_t{1});
    Decision a = chain.evaluate(make_req("ls"));
    CHECK(a.kind == Decision::Kind::Allow);
    CHECK_EQ(a.policy, std::string("chain"));              // all-Allow result names the chain
    CHECK(!a.reason.empty());
}

TEST(pol_chain_short_circuits_on_deny) {
    auto first  = std::make_unique<FixedPolicy>(Decision::Kind::Allow, "first");
    auto deny   = std::make_unique<FixedPolicy>(Decision::Kind::Deny, "deny");
    auto after  = std::make_unique<FixedPolicy>(Decision::Kind::Allow, "after");
    auto asker  = std::make_unique<FixedPolicy>(Decision::Kind::Ask, "asker");
    FixedPolicy* pf = first.get();
    FixedPolicy* pd = deny.get();
    FixedPolicy* pa = after.get();
    FixedPolicy* pk = asker.get();
    PolicyChain chain;
    chain.add(std::move(first));
    chain.add(std::move(deny));
    chain.add(std::move(after));
    chain.add(std::move(asker));
    Decision d = chain.evaluate(make_req("ls"));
    CHECK(d.kind == Decision::Kind::Deny);
    CHECK_EQ(d.policy, std::string("deny"));
    CHECK_EQ(pf->calls, 1);
    CHECK_EQ(pd->calls, 1);
    CHECK_EQ(pa->calls, 0);                                // never evaluated
    CHECK_EQ(pk->calls, 0);
}

TEST(pol_chain_deny_after_ask_still_wins) {
    PolicyChain chain;
    chain.add(std::make_unique<FixedPolicy>(Decision::Kind::Ask, "ask"));
    chain.add(std::make_unique<FixedPolicy>(Decision::Kind::Deny, "deny"));
    Decision d = chain.evaluate(make_req("ls"));
    CHECK(d.kind == Decision::Kind::Deny);
    CHECK_EQ(d.policy, std::string("deny"));
}

TEST(pol_chain_all_27_combinations) {
    const Decision::Kind kinds[3] = {Decision::Kind::Allow, Decision::Kind::Ask, Decision::Kind::Deny};
    const char* names[3] = {"p0", "p1", "p2"};
    for (int a = 0; a < 3; ++a)
        for (int b = 0; b < 3; ++b)
            for (int c = 0; c < 3; ++c) {
                const int pick[3] = {a, b, c};
                PolicyChain chain;
                for (int i = 0; i < 3; ++i)
                    chain.add(std::make_unique<FixedPolicy>(kinds[pick[i]], names[i]));
                Decision d = chain.evaluate(make_req("ls"));

                // Expected: first Deny; else first Ask; else Allow from the chain.
                int deny_at = -1, ask_at = -1;
                for (int i = 0; i < 3; ++i) {
                    if (kinds[pick[i]] == Decision::Kind::Deny && deny_at < 0) deny_at = i;
                    if (kinds[pick[i]] == Decision::Kind::Ask && ask_at < 0) ask_at = i;
                }
                if (deny_at >= 0) {
                    CHECK(d.kind == Decision::Kind::Deny);
                    CHECK_EQ(d.policy, std::string(names[deny_at]));
                } else if (ask_at >= 0) {
                    CHECK(d.kind == Decision::Kind::Ask);
                    CHECK_EQ(d.policy, std::string(names[ask_at]));
                } else {
                    CHECK(d.kind == Decision::Kind::Allow);
                    CHECK_EQ(d.policy, std::string("chain"));
                }
                CHECK(!d.reason.empty());
            }
}

TEST(pol_nested_chain_keeps_leaf_policy_name) {
    auto inner = std::make_unique<PolicyChain>();
    inner->add(std::make_unique<AllowlistPolicy>(std::vector<std::string>{"ls"}));
    PolicyChain outer;
    outer.add(std::make_unique<FixedPolicy>(Decision::Kind::Allow, "ok"));
    outer.add(std::move(inner));
    CHECK(outer.evaluate(make_req("ls")).kind == Decision::Kind::Allow);
    Decision d = outer.evaluate(make_req("rm"));
    CHECK(d.kind == Decision::Kind::Deny);
    CHECK_EQ(d.policy, std::string("allowlist"));          // leaf, not "chain"

    // An Ask from a nested chain also propagates unchanged.
    auto in2 = std::make_unique<PolicyChain>();
    in2->add(std::make_unique<ConfirmPolicy>(std::vector<std::string>{"git"}));
    PolicyChain o2;
    o2.add(std::move(in2));
    Decision k = o2.evaluate(make_req("git", {"status"}));
    CHECK(k.kind == Decision::Kind::Ask);
    CHECK_EQ(k.policy, std::string("confirm"));
}

TEST(pol_default_chain_end_to_end_decisions) {
    // Same chain main.cpp builds (spec §5.4): patterns, allowlist, confirm, ratelimit.
    ManualClock clock(0);
    PolicyChain chain;
    chain.add(std::make_unique<ArgumentPatternPolicy>(std::vector<std::string>{";", "|", "&", "`", "$(", ">", "<", "rm -rf", "sudo"}));
    chain.add(std::make_unique<AllowlistPolicy>(std::vector<std::string>{"ls", "cat", "echo", "grep", "wc", "head", "tail", "git", "make", "g++", "python3"}));
    chain.add(std::make_unique<ConfirmPolicy>(std::vector<std::string>{"git", "make", "g++", "python3"}));
    auto rate = std::make_unique<RateLimitPolicy>(5, 60.0, clock);
    RateLimitPolicy* rp = rate.get();
    chain.add(std::move(rate));

    CHECK(chain.evaluate(make_req("ls")).kind == Decision::Kind::Allow);
    Decision g = chain.evaluate(make_req("git", {"status"}));
    CHECK(g.kind == Decision::Kind::Ask);                  // Ask still uses a rate slot
    CHECK_EQ(rp->tracked(), std::size_t{2});

    Decision bad = chain.evaluate(make_req("cat", {"a;", "rm", "b"}));
    CHECK(bad.kind == Decision::Kind::Deny);
    CHECK_EQ(bad.policy, std::string("patterns"));
    CHECK(chain.evaluate(make_req("curl", {"example.com"})).policy == "allowlist");
    CHECK_EQ(rp->tracked(), std::size_t{2});               // denied early: no slot used

    for (int i = 0; i < 3; ++i) chain.evaluate(make_req("ls"));   // fills the 5 slots
    Decision limited = chain.evaluate(make_req("ls"));
    CHECK(limited.kind == Decision::Kind::Deny);
    CHECK_EQ(limited.policy, std::string("ratelimit"));
}
// skills

namespace {
// Builds a graph from edges like {"a","b"} (a requires b). Every "from" is a
// node; "to" names are added as nodes only if listed in `extra_nodes`.
DepGraph make_graph(const std::vector<std::string>& nodes,
                    const std::vector<std::pair<std::string, std::string>>& edges) {
    DepGraph g;
    for (const std::string& n : nodes) g.add_node(n);
    for (const auto& e : edges) g.add_edge(e.first, e.second);
    return g;
}
}  // namespace

TEST(graph_chain_order_and_basic_api) {
    DepGraph g = make_graph({"a", "b", "c"}, {{"a", "b"}, {"b", "c"}});
    std::vector<std::string> order;
    std::string error;
    REQUIRE(g.order_from("a", &order, &error));
    CHECK_EQ(order, (std::vector<std::string>{"c", "b", "a"}));
    REQUIRE(g.order_from("b", &order, &error));            // only what b needs
    CHECK_EQ(order, (std::vector<std::string>{"c", "b"}));
    REQUIRE(g.order_from("c", &order, &error));
    CHECK_EQ(order, (std::vector<std::string>{"c"}));

    CHECK(!g.add_node("a"));                               // duplicate node
    CHECK(!g.add_edge("a", "b"));                          // duplicate edge
    CHECK(!g.add_edge("zzz", "a"));                        // unknown `from`
    CHECK(g.add_edge("c", "ghost"));                       // `to` need not exist yet
    CHECK_EQ(g.node_count(), std::size_t{3});
    CHECK(g.has_node("a"));
    CHECK(!g.has_node("ghost"));
    CHECK_EQ(g.requirements("a"), (std::vector<std::string>{"b"}));
    CHECK(g.requirements("nope").empty());
}

TEST(graph_diamond_each_skill_exactly_once) {
    DepGraph g = make_graph({"a", "b", "c", "d"}, {{"a", "b"}, {"a", "c"}, {"b", "d"}, {"c", "d"}});
    std::vector<std::string> order;
    std::string error;
    REQUIRE(g.order_from("a", &order, &error));
    CHECK_EQ(order, (std::vector<std::string>{"d", "b", "c", "a"}));
    CHECK_EQ(order.size(), std::size_t{4});
}

TEST(graph_edge_order_decides_visit_order) {
    DepGraph g = make_graph({"a", "x", "y"}, {{"a", "y"}, {"a", "x"}});
    std::vector<std::string> order;
    std::string error;
    REQUIRE(g.order_from("a", &order, &error));
    CHECK_EQ(order, (std::vector<std::string>{"y", "x", "a"}));
}

TEST(graph_cycle_messages_exact) {
    std::vector<std::string> order;
    std::string error;

    DepGraph self = make_graph({"a"}, {{"a", "a"}});
    CHECK(!self.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("cycle: a -> a"));

    DepGraph three = make_graph({"a", "b", "c"}, {{"a", "b"}, {"b", "c"}, {"c", "a"}});
    CHECK(!three.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("cycle: a -> b -> c -> a"));

    // The cycle does not include the root: only the path from the repeated node.
    DepGraph tail = make_graph({"a", "b", "c"}, {{"a", "b"}, {"b", "c"}, {"c", "b"}});
    CHECK(!tail.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("cycle: b -> c -> b"));

    // A finished sibling (b) must not appear in the reported cycle.
    DepGraph sib = make_graph({"a", "b", "c"}, {{"a", "b"}, {"a", "c"}, {"c", "a"}});
    CHECK(!sib.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("cycle: a -> c -> a"));
}

TEST(graph_missing_and_unknown_messages) {
    std::vector<std::string> order;
    std::string error;
    DepGraph g = make_graph({"a", "b"}, {{"a", "b"}, {"b", "gone"}});
    CHECK(!g.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("missing: gone (required by b)"));
    CHECK(!g.order_from("nope", &order, &error));
    CHECK_EQ(error, std::string("unknown: nope"));

    // First problem met wins: here b's missing requirement comes before c's cycle.
    DepGraph two = make_graph({"a", "b", "c"}, {{"a", "b"}, {"a", "c"}, {"b", "gone"}, {"c", "c"}});
    CHECK(!two.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("missing: gone (required by b)"));
}

TEST(graph_dependents_distance_then_name) {
    // d is required by b and c; b and c by a; e requires a (distance 3 from d).
    DepGraph g = make_graph({"a", "b", "c", "d", "e", "z"},
                            {{"a", "b"}, {"a", "c"}, {"b", "d"}, {"c", "d"}, {"e", "a"}});
    CHECK_EQ(g.dependents("d"), (std::vector<std::string>{"b", "c", "a", "e"}));
    CHECK_EQ(g.dependents("b"), (std::vector<std::string>{"a", "e"}));
    CHECK(g.dependents("e").empty());
    CHECK(g.dependents("z").empty());
    CHECK(g.dependents("nobody").empty());

    // Alphabetical inside a level, nearest level first (m1 is far, a9 is near).
    DepGraph h = make_graph({"t", "m1", "a9", "b1", "x"}, {{"b1", "t"}, {"a9", "t"}, {"m1", "b1"}, {"x", "m1"}});
    CHECK_EQ(h.dependents("t"), (std::vector<std::string>{"a9", "b1", "m1", "x"}));
}

TEST(graph_dependents_missing_node_and_cycles_terminate) {
    DepGraph g = make_graph({"a", "b"}, {{"a", "gone"}, {"b", "a"}});
    CHECK_EQ(g.dependents("gone"), (std::vector<std::string>{"a", "b"}));   // `gone` is not a node

    DepGraph cyc = make_graph({"a", "b", "c"}, {{"a", "b"}, {"b", "c"}, {"c", "a"}});
    CHECK_EQ(cyc.dependents("a"), (std::vector<std::string>{"c", "b"}));    // never lists `a` itself
}

TEST(graph_long_chain_does_not_overflow_stack) {
    const int n = 50000;
    DepGraph g;
    for (int i = 0; i < n; ++i) g.add_node("s" + std::to_string(i));
    for (int i = 0; i + 1 < n; ++i) g.add_edge("s" + std::to_string(i), "s" + std::to_string(i + 1));
    std::vector<std::string> order;
    std::string error;
    REQUIRE(g.order_from("s0", &order, &error));
    CHECK_EQ(order.size(), static_cast<std::size_t>(n));
    CHECK_EQ(order.front(), std::string("s" + std::to_string(n - 1)));
    CHECK_EQ(order.back(), std::string("s0"));
    CHECK_EQ(g.dependents("s" + std::to_string(n - 1)).size(), static_cast<std::size_t>(n - 1));
}

TEST(index_postings_once_per_document) {
    SkillIndex ix;
    ix.add(0, "table table TABLE report");
    ix.add(1, "Table, and: Report!");
    REQUIRE(ix.postings("table") != nullptr);
    CHECK_EQ(*ix.postings("table"), (std::vector<std::size_t>{0, 1}));
    CHECK_EQ(*ix.postings("report"), (std::vector<std::size_t>{0, 1}));
    CHECK(ix.postings("missing") == nullptr);
    CHECK(ix.postings("Table") == nullptr);                // keys are lowercase
    CHECK_EQ(ix.word_count(), std::size_t{3});             // table, report, and
}

TEST(index_search_edge_cases_and_k) {
    SkillIndex ix;
    ix.add(0, "alpha beta");
    ix.add(1, "beta gamma");
    ix.add(2, "alpha beta gamma");
    CHECK(ix.search("", 5).empty());
    CHECK(ix.search("   ", 5).empty());
    CHECK(ix.search("zzz qqq", 5).empty());
    CHECK(ix.search("alpha", 0).empty());                  // k == 0
    CHECK_EQ(ix.search("alpha beta gamma", 2), (std::vector<std::size_t>{2, 0}));
    CHECK_EQ(ix.search("alpha beta gamma", 99), (std::vector<std::size_t>{2, 0, 1}));
    // A repeated query word counts once: "alpha alpha beta" = 2 words, not 3.
    CHECK_EQ(ix.search("alpha alpha beta", 9), (std::vector<std::size_t>{0, 2, 1}));
    CHECK_EQ(ix.search("ALPHA", 9), (std::vector<std::size_t>{0, 2}));
    CHECK(SkillIndex().search("anything", 3).empty());
}

TEST(index_ties_smaller_doc_id_first_and_matches_linear) {
    std::mt19937 rng(31337);
    const char* vocab[] = {"csv", "table", "json", "report", "chart", "format", "parse", "sales",
                           "number", "date", "merge", "clean"};
    std::vector<std::string> docs;
    SkillIndex ix;
    for (std::size_t id = 0; id < 300; ++id) {
        std::string d;
        for (int w = 0; w < 5; ++w) d += std::string(vocab[rng() % 12]) + " ";
        docs.push_back(d);
        ix.add(id, d);
    }
    for (int q = 0; q < 200; ++q) {
        std::string query;
        for (int w = 0; w < 1 + static_cast<int>(rng() % 4); ++w) query += std::string(vocab[rng() % 12]) + " ";
        std::size_t k = 1 + rng() % 20;
        CHECK_EQ(ix.search(query, k), linear_search(docs, query, k));
    }
}

TEST(index_timing_vs_linear_scan) {
    std::mt19937 rng(2025);
    std::vector<std::string> vocab;
    for (int i = 0; i < 400; ++i) vocab.push_back("w" + std::to_string(i));
    const std::vector<std::string> queries{"w1 w2", "w10 w200", "w399 w5", "w77 w78", "w150 w3"};

    std::printf("    [timing] avg ms per query (2-word queries)\n");
    std::printf("    %8s %12s %12s %10s\n", "docs", "index", "linear", "speedup");
    for (std::size_t n : {100u, 1000u, 5000u}) {
        std::vector<std::string> docs;
        SkillIndex ix;
        for (std::size_t id = 0; id < n; ++id) {
            std::string d;
            for (int w = 0; w < 30; ++w) d += vocab[rng() % vocab.size()] + " ";
            docs.push_back(d);
            ix.add(id, d);
        }
        using clock = std::chrono::steady_clock;
        const int reps = 20;
        std::size_t sink = 0;
        auto t0 = clock::now();
        for (int r = 0; r < reps; ++r) for (const auto& q : queries) sink += ix.search(q, 5).size();
        auto t1 = clock::now();
        for (int r = 0; r < reps; ++r) for (const auto& q : queries) sink += linear_search(docs, q, 5).size();
        auto t2 = clock::now();
        const double runs = static_cast<double>(reps) * static_cast<double>(queries.size());
        double ms_ix  = std::chrono::duration<double, std::milli>(t1 - t0).count() / runs;
        double ms_lin = std::chrono::duration<double, std::milli>(t2 - t1).count() / runs;
        std::printf("    %8zu %12.4f %12.4f %9.1fx\n", static_cast<std::size_t>(n), ms_ix, ms_lin, ms_lin / ms_ix);
        CHECK(sink > 0);
    }
}
// Bounus AVL balancing

static std::vector<std::uint64_t> ids_in_order(const MemoryIndex& t) {
    std::vector<std::uint64_t> ids;
    t.for_each_in_order([&](const MemoryRecord& r) { ids.push_back(r.id); });
    return ids;
}

struct MemoryIndexTestAccess {
    // Returns the subtree's height, or -1 if any invariant is broken.
    static int check_node(const MemoryIndex::Node* n, std::uint64_t lo, std::uint64_t hi,
                          bool has_lo, bool has_hi, std::size_t* count) {
        if (n == nullptr) return 0;
        if ((has_lo && n->rec.id <= lo) || (has_hi && n->rec.id >= hi)) return -1;
        int lh = check_node(n->left, lo, n->rec.id, has_lo, true, count);
        int rh = check_node(n->right, n->rec.id, hi, true, has_hi, count);
        if (lh < 0 || rh < 0) return -1;
        if (lh - rh > 1 || rh - lh > 1) return -1;                // unbalanced
        int h = 1 + (lh > rh ? lh : rh);
        if (n->height != h) return -1;                            // stale stored height
        ++*count;
        return h;
    }
    static bool is_valid_avl(const MemoryIndex& t) {
        std::size_t count = 0;
        int h = check_node(t.root_, 0, 0, false, false, &count);
        return h >= 0 && count == t.size() && static_cast<std::size_t>(h) == t.height();
    }
};

TEST(avl_four_rotation_cases_by_hand) {
    // Each triple would be a height-3 chain or zig-zag in a plain BST.
    const std::vector<std::vector<std::uint64_t>> cases{
        {3, 2, 1},    // left-left   -> right rotation
        {1, 2, 3},    // right-right -> left rotation
        {3, 1, 2},    // left-right  -> double rotation
        {1, 3, 2}};   // right-left  -> double rotation
    for (const auto& order : cases) {
        MemoryIndex t;
        for (std::uint64_t id : order) REQUIRE(t.insert(MemoryRecord{id, "x"}));
        CHECK_EQ(t.height(), std::size_t{2});
        CHECK(MemoryIndexTestAccess::is_valid_avl(t));
        CHECK_EQ(ids_in_order(t), (std::vector<std::uint64_t>{1, 2, 3}));
        for (std::uint64_t id : {1, 2, 3}) CHECK(t.find(id) != nullptr);
    }
    // 1..7 sequentially gives a perfect tree of height 3.
    MemoryIndex perfect;
    for (std::uint64_t id = 1; id <= 7; ++id) perfect.insert(MemoryRecord{id, "x"});
    CHECK_EQ(perfect.height(), std::size_t{3});
}

TEST(avl_remove_rebalances) {
    // Perfect tree of 1..7; removing 7 and 6 leaves the right side too short.
    MemoryIndex t;
    for (std::uint64_t id = 1; id <= 7; ++id) t.insert(MemoryRecord{id, "x"});
    CHECK(t.remove(7));
    CHECK(t.remove(6));
    CHECK(t.remove(5));
    CHECK_EQ(ids_in_order(t), (std::vector<std::uint64_t>{1, 2, 3, 4}));
    CHECK(t.height() <= avl_max_height(4));
    CHECK(MemoryIndexTestAccess::is_valid_avl(t));
    // Removing a node with two children whose successor has a right child.
    MemoryIndex u;
    for (std::uint64_t id : {10, 5, 20, 3, 7, 15, 25, 12, 17, 30}) u.insert(MemoryRecord{id, "x"});
    CHECK(u.remove(10));
    CHECK(u.remove(20));
    CHECK_EQ(ids_in_order(u), (std::vector<std::uint64_t>{3, 5, 7, 12, 15, 17, 25, 30}));
    for (std::uint64_t id : {3, 5, 7, 12, 15, 17, 25, 30}) CHECK(u.find(id) != nullptr);
    CHECK(u.find(10) == nullptr);
    CHECK(u.find(20) == nullptr);
    CHECK(u.height() <= avl_max_height(8));
    CHECK(MemoryIndexTestAccess::is_valid_avl(u));
}

TEST(avl_height_10000_sequential_and_after_random_removes) {
    const std::uint64_t n = 10000;
    MemoryIndex t;
    for (std::uint64_t i = 1; i <= n; ++i) REQUIRE(t.insert(MemoryRecord{i, "x"}));
    CHECK_EQ(t.size(), static_cast<std::size_t>(n));
    CHECK(MemoryIndexTestAccess::is_valid_avl(t));
    CHECK(t.height() <= 20);                              // spec example: <= 20 for 10,000
    CHECK(t.height() <= avl_max_height(n));
    std::printf("    [avl] 10,000 sequential inserts: height %zu (bound %zu)\n",
                t.height(), avl_max_height(n));

    // Remove 5,000 random ids; check the bound every 500 removals.
    std::vector<std::uint64_t> ids(n);
    for (std::uint64_t i = 0; i < n; ++i) ids[i] = i + 1;
    std::mt19937 rng(8675309);
    std::shuffle(ids.begin(), ids.end(), rng);
    for (std::size_t i = 0; i < 5000; ++i) {
        REQUIRE(t.remove(ids[i]));
        if (i % 500 == 499) {
            CHECK(t.height() <= avl_max_height(t.size()));
            CHECK(MemoryIndexTestAccess::is_valid_avl(t));
        }
    }
    CHECK_EQ(t.size(), std::size_t{5000});
    CHECK(t.height() <= avl_max_height(5000));
    std::printf("    [avl] after 5,000 random removes: height %zu (bound %zu)\n",
                t.height(), avl_max_height(5000));
    for (std::size_t i = 0; i < 5000; ++i) CHECK(t.find(ids[i]) == nullptr);
    for (std::size_t i = 5000; i < n; ++i) CHECK(t.find(ids[i]) != nullptr);
    std::vector<std::uint64_t> got = ids_in_order(t);
    CHECK(std::is_sorted(got.begin(), got.end()));
    CHECK_EQ(got.size(), std::size_t{5000});

    // Worst case for an unbalanced tree: delete in ascending order until empty.
    MemoryIndex q;
    for (std::uint64_t i = 1; i <= 4000; ++i) q.insert(MemoryRecord{i, "x"});
    for (std::uint64_t i = 1; i <= 4000; ++i) {
        REQUIRE(q.remove(i));
        if (i % 100 == 0) {
            CHECK(q.height() <= avl_max_height(q.size()));
            CHECK(MemoryIndexTestAccess::is_valid_avl(q));
        }
    }
    CHECK_EQ(q.size(), std::size_t{0});
    CHECK_EQ(q.height(), std::size_t{0});
}

TEST(avl_stays_balanced_after_every_random_operation) {
    // 8,000 random inserts/removes; after EVERY one the height bound and the
    // contents (against a plain vector<bool> model) are checked.
    std::mt19937 rng(424242);
    const std::uint64_t universe = 400;
    MemoryIndex t;
    std::vector<bool> present(universe, false);
    std::size_t count = 0;
    for (int step = 0; step < 8000; ++step) {
        std::uint64_t id = rng() % universe;
        if (rng() % 100 < 55) {
            bool ok = t.insert(MemoryRecord{id, "x"});
            CHECK_EQ(ok, !present[id]);
            if (ok) ++count;
            present[id] = true;
        } else {
            bool ok = t.remove(id);
            CHECK_EQ(ok, static_cast<bool>(present[id]));
            if (ok) --count;
            present[id] = false;
        }
        REQUIRE(t.size() == count);
        REQUIRE(t.height() <= avl_max_height(count));
        REQUIRE(MemoryIndexTestAccess::is_valid_avl(t));       // full invariants after EVERY operation
    }
    std::vector<std::uint64_t> want;
    for (std::uint64_t i = 0; i < universe; ++i) if (present[i]) want.push_back(i);
    CHECK_EQ(ids_in_order(t), want);
    for (std::uint64_t i = 0; i < universe; ++i) CHECK_EQ(t.find(i) != nullptr, static_cast<bool>(present[i]));
}

TEST(avl_large_sequential_find_is_fast) {
    // 50,000 sequential ids: a plain BST would make 50,000 finds cost ~1.25 billion steps.
    MemoryIndex t;
    for (std::uint64_t i = 1; i <= 50000; ++i) t.insert(MemoryRecord{i, "x"});
    CHECK(t.height() <= avl_max_height(50000));
    using clock = std::chrono::steady_clock;
    auto t0 = clock::now();
    std::size_t found = 0;
    for (std::uint64_t i = 1; i <= 50000; ++i) found += (t.find(i) != nullptr);
    double ms = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    CHECK_EQ(found, std::size_t{50000});
    CHECK(ms < 2000.0);
}
int main(int argc, char** argv) { return mt::run_all(argc, argv); }
