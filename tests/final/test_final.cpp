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
    CHECK_EQ(t.height(), std::size_t{4});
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
    CHECK_EQ(seq.height(), std::size_t{1000});
    CHECK(shuf.height() < 60);
    std::printf("    [height] n=%llu sequential: %zu, shuffled: %zu\n",
                static_cast<unsigned long long>(n), seq.height(), shuf.height());

    // 5,000 sequential ids still work (find, remove, destructor).
    MemoryIndex big;
    for (std::uint64_t i = 1; i <= 5000; ++i) REQUIRE(big.insert(MemoryRecord{i, "x"}));
    CHECK_EQ(big.height(), std::size_t{5000});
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

int main(int argc, char** argv) { return mt::run_all(argc, argv); }
