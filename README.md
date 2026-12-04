# MiniHarness: Memory, Command Policy, and Skills

**ECE 309 Final Project** · Athena Larson · ECE 309 Fall 2026

MiniHarness is a small C++17 command-line agent harness. A model (here a deterministic scripted or replayed one, so no network or API key is needed) holds a conversation and calls tools. This final project adds the three things an agent needs next, each built on data structures written from scratch instead of taken from the STL (no `priority_queue`, `std::map`, `std::list`, etc.; the LRU cache pairs a hash map with a hand-written linked list):

| Feature | What it does | Core data structures |
|---|---|---|
| **Memory** | The model can `remember`, `recall`, `forget` and list facts, persisted across runs. When a conversation outgrows its token budget, the harness decides which messages to drop. | AVL tree, binary min-heap, top-k selection |
| **Command policy** | The model can ask to run a shell command. Every request passes through a chain of Allow / Deny / Ask rules first. **Commands are only simulated; nothing is ever executed.** | Polymorphic policies, composite pattern, queue (sliding-window rate limit) |
| **Skills** | A skill is a folder of instructions the model can load on demand. Skills can require other skills, so loading one loads its requirements first, in a valid order. | Directed graph (DFS + BFS), inverted index, LRU cache (hash map + hand-written doubly linked list) |

```text
                 ┌────────────────────────────────────────────────────────────┐
                 │                          Harness                           │
   user input ──►│   run loop + tool loop                                     │
                 │        │                                                   │
                 │        ├── before every model call: select_context         │
                 │        │      (token budget, MinHeap)                      │
                 │        ▼                                                   │
                 │   ToolRegistry ──► tools                                   │
                 │        │                                                   │
                 │        ├── remember / recall / forget / list_memories      │
                 │        │      MemoryStore ──► MemoryIndex (AVL)            │
                 │        │                      top_k (MinHeap)              │
                 │        ├── list_skills / load_skill / skill_dependents     │
                 │        │      SkillCatalog ──► DepGraph (DFS/BFS)          │
                 │        │                       SkillIndex, LruCache        │
                 │        └── run_command                                     │
                 │               PolicyChain + 4 policies                     │
                 └────────────────────────────────────────────────────────────┘
```

## Contents
- [What I implemented](#what-i-implemented)
- [Design highlights](#design-highlights)
- [Building and running](#building-and-running)
- [Tools the model can call](#tools-the-model-can-call)
- [Testing](#testing)
- [Performance results](#performance-results)
- [Security model](#security-model)
- [Repository layout](#repository-layout)
- [Notes and disclosures](#notes-and-disclosures)

## What I implemented

Everything else (the harness loop, JSON, tools, scripted model, transcripts) was provided. The files below are mine.

| Component | File(s) | Implementation | Cost |
|---|---|---|---|
| `MinHeap<T, Less>`, `top_k` | `include/util/min_heap.h` | Array-backed binary heap; sift-up and sift-down compare only through the `Less` functor | push/pop O(log n); `top_k` O(n log k) |
| `LruCache<K, V>` | `include/util/lru_cache.h` | `unordered_map` from key to node, plus a hand-written doubly linked list ordered by recency | get / put / erase O(1) average |
| `MemoryIndex` | `src/memory/memory_index.cpp` + private part of `include/memory/memory_index.h` | **AVL tree** keyed by memory id; stored node heights, four rotation cases | insert / find / remove O(log n) |
| `select_context` | `src/memory/context_builder.cpp` | Drops the least valuable unprotected messages first, using a min-heap of `(drop rank, index)` | O(n log n) |
| Policies | `src/policy/policies.cpp` | `AllowlistPolicy`, `ArgumentPatternPolicy`, `ConfirmPolicy`, `RateLimitPolicy` | O(1) / O(patterns) |
| `PolicyChain` | `src/policy/policy_chain.cpp` | Composite policy: first Deny wins, else first Ask, else Allow; empty chain denies | O(policies) |
| `DepGraph` | `src/skills/dep_graph.cpp` + private part of `include/skills/dep_graph.h` | Three-color DFS for load order and exact error messages; level-by-level BFS for dependents | O(V + E) |
| `SkillIndex` | `src/skills/skill_index.cpp` | Inverted index; scores only the posting lists of the query's words, ranks with `top_k` | O(m log k) for m matching documents |

## Design highlights

**LRU cache.** A `get` hit unlinks the node from the middle of the list and re-inserts it at the head; a `put` into a full cache unlinks the tail, erases its key from the map *before* `delete`, then inserts the new node at the head. Every operation is a fixed number of pointer writes plus one hash lookup. `clear()` and the destructor save `next` before freeing each node.

**`top_k` and the heap.** The heap holds the best k items seen so far, with the *worst* of them at the root, so each of the n items costs one comparison and, rarely, an O(log k) replacement. The heap uses only the supplied `Less` (never `operator<`), so it works with lambdas and types that have no `<`.

**AVL balancing (bonus).** Memory ids arrive in increasing order, which turns a plain binary search tree into a linked list. `MemoryIndex` therefore stores each node's height and rebalances every node on the path back up after `insert` and `remove` (single rotations for left-left and right-right, double rotations for left-right and right-left). The public interface is identical to the plain BST. The original unbalanced version is kept in `bench/unbalanced/` for comparison.

**`select_context`.** System messages, pinned messages and the newest `keep_recent` messages are never dropped. If the total is still over budget afterwards, `over_budget` is reported rather than breaking the rules. The code also guards against `keep_recent > size`, where `n - keep_recent` would wrap around.

**Policies.** The rate limiter keeps a queue of timestamps. Expired entries are popped from the front, only *allowed* requests are recorded (so denied requests cannot extend a block), and memory stays O(max). A request exactly one window old no longer counts. In the chain, a Deny always overrides an earlier Ask, and a nested chain keeps the leaf policy's name in its decision.

**Dependency graph.** DFS uses three colors: *gray* means "on the current path" and *black* means "finished". An edge to a gray node is a cycle; an edge to a black node is not, so diamonds are never mistaken for cycles. The search is iterative with an explicit stack, so a 50,000-skill chain does not overflow the call stack. A cycle message such as `cycle: b -> c -> b` is built from the path vector, so it never includes finished siblings.

**Inverted index.** Each word maps to the sorted list of documents containing it (once per document). Search only touches the posting lists of the query's words, scores documents by the number of distinct matching words, and breaks ties by smaller document id.

See [`docs/design-log-final.md`](docs/design-log-final.md) for the arguments and measurements behind these choices.

## Building and running

**Requirements:** Linux or WSL2, a C++17 compiler (developed with g++ 13), CMake 3.16 or newer. No external libraries.

```bash
cmake -S . -B build            # AddressSanitizer + UBSan are ON by default
cmake --build build -j
```

This submission uses my own carried-over P2/P3 files in `src/core/` and `src/tools/`. To build against the instructor's references instead:

```bash
cmake -S . -B build -DUSE_P2_REFERENCE=ON -DUSE_P3_REFERENCE=ON
```

Add `-DMH_WERROR=ON` to treat warnings as errors, as the grader does.

### Running the tests

```bash
./build/test_p2 && ./build/test_loop     # earlier projects (regression)
./build/test_final                       # my tests for this project
cd build && ctest --output-on-failure    # everything, including the end-to-end goldens
```

### Trying the harness

```bash
./build/miniharness --script scripts/memory_demo.script
./build/miniharness --script scripts/policy_demo.script     # asks two y/n questions
./build/miniharness --script scripts/skills_demo.script
./build/miniharness --script scripts/context_demo.script --context-budget 1450 --keep-recent 2
./build/miniharness --script scripts/memory_demo.script --memory my_memories.txt   # run twice: memories persist
./build/miniharness --tools                                  # list every registered tool
```

| Flag | Meaning |
|---|---|
| `--script FILE` / `--replay FILE` | drive the conversation from a scripted model or replay a saved transcript |
| `--save FILE` | write the full conversation (never trimmed) |
| `--skills DIR` | skill library to scan (default `./skills` if it exists) |
| `--memory FILE` | load memories from FILE and save after every change |
| `--audit FILE` | append every `run_command` decision to FILE |
| `--context-budget N` | send the model at most about N tokens (0 = everything) |
| `--keep-recent N` | the N newest messages are never dropped (default 4) |
| `--max-turns N`, `--max-tool-steps N` | safety limits for the run loop |
| `--workspace DIR` | root directory the file tools may touch |
| `--no-tools` | behave exactly like the P2 harness |

## Tools the model can call

| Tool | Arguments | Result | Uses |
|---|---|---|---|
| `remember` | `text` | `remembered m3` | AVL insert |
| `recall` | `query`, optional `k` (default 3) | `m3: ...` lines, best first | `top_k`, in-order traversal |
| `forget` | `id` such as `"m3"` | `forgot m3` | AVL remove |
| `list_memories` | none | every memory, oldest first | in-order traversal |
| `list_skills` | optional `query`, optional `k` (default 5) | `name: description` lines | `SkillIndex::search` |
| `load_skill` | `name` | skill bodies, dependencies first | `DepGraph::order_from`, `LruCache` |
| `skill_dependents` | `name` | `depend on X: a b c` | `DepGraph::dependents` |
| `run_command` | `program`, optional `args` | `[simulated] $ ...` or `denied by ...` | `PolicyChain` |

Behaviors worth knowing: a decision of **Ask** prompts ``[confirm] Run `git status`? (y/n)`` and only `y`, `Y` or `yes` allows it; the audit log entry is written *before* the simulated command "runs"; skill bodies are read lazily from disk the first time they are loaded and then served from the LRU cache.

## Testing

| Suite | Result |
|---|---|
| `test_final` (my tests) | **52 / 52** |
| `test_p2` (P2 regression) | 14 / 14 |
| `test_loop` (P3 tool loop) | 9 / 9 |
| End-to-end golden sessions (`tests/e2e/run_e2e.sh`) | 11 / 11 (the 4 new ones and the 7 from P3) |

All suites were built with AddressSanitizer and UBSan enabled and warnings as errors (`-Wall -Wextra -Wpedantic -Werror`). `ctest --output-on-failure` reports 100% of the 4 registered suites passing (`p2_regression`, `p3_tool_loop`, `final`, `e2e`) with my own P2/P3 code.

`tests/final/test_final.cpp` covers, per component:
- **Heap / `top_k`:** empty-heap exceptions, custom comparators, duplicates, `k = 0`, `k > n`, agreement with a full sort on 100,000 values, and a comparison-counting test that rules out a hidden sort.
- **LRU:** update in place, capacity 0 and 1, erasing the head, middle and tail, statistics, and a 20,000-operation comparison against a reference model.
- **AVL tree:** the three removal cases, removing through the root, duplicates, the four rotation cases by hand, 5,000 and 50,000 sequential ids, and random operations checked against a model.
- **`select_context`:** protected messages, drop order, `keep_recent > n`, and the over-budget flag.
- **Policies:** every policy, the window boundary, bounded memory, all 27 three-child chain combinations, short-circuiting, and nesting.
- **Dependency graph / index:** exact orders and error strings, diamonds, cycles that do not include the root, a 50,000-node chain, `dependents` ordering, and 200 randomized searches compared against the provided `linear_search`.

**The AVL tests check the real invariants, not just the height.** A test-only `friend` helper verifies BST order, stored heights, every balance factor within ±1 and the node count after each of 8,000 random operations. I confirmed the tests have teeth with mutation testing: three deliberately broken versions (no rebalance on remove, no double rotation, a stale height after a rotation) each make tests fail.

## Performance results

Timings are printed by `test_final` in the default build (sanitizers on), so absolute values are inflated and vary by machine; the ratios matter. AVL timings are `-O2` without sanitizers (`bench/avl_bench.cpp`).

**`top_k` vs full sort** (100,000 random ints, k = 10): about 9 ms vs about 68 ms.

**Inverted index vs linear scan** (2-word queries, 30 words per document):

| Documents | Index (ms/query) | Linear (ms/query) | Speedup |
|---|---|---|---|
| 100 | 0.042 | 8.29 | ~196× |
| 1,000 | 0.167 | 81.8 | ~490× |
| 5,000 | 0.780 | 405.7 | ~520× |

**Plain BST vs AVL** (sequential ids, the real workload):

| Ids | Height before → after | Insert before → after | Find before → after |
|---|---|---|---|
| 10,000 | 10,000 → 14 | 61 ms → 0.76 ms | 73 ms → 0.08 ms |
| 50,000 | 50,000 → 16 | 1.56 s → 4.6 ms | 1.99 s → 0.68 ms |

AVL costs a little on shuffled input (50,000 random inserts went from 6.2 ms to 11.6 ms and removes from 6.8 ms to 9.0 ms) because of the rotations and height updates.

To reproduce the BST/AVL comparison, the build commands are in the comment at the top of `bench/avl_bench.cpp`.

## Security model

`run_command` is the one tool that could be dangerous, so every request goes through the default chain: **patterns → allowlist → confirm → rate limit.**

- **Blocks:** shell chaining and redirection characters (`; | & \` $( > <`), `rm -rf` and `sudo`; any program not on the allowlist; more than 5 commands per 60 seconds.
- **Asks first:** `git`, `make`, `g++`, `python3`.
- **Does not block:** what an *allowed* program does. `python3 -c "..."` contains none of the forbidden strings and could still read or delete files, and `make` / `g++` can run arbitrary commands. The pattern list is a substring blacklist, and the scheme relies on a person reading each confirmation. Real isolation would need a sandbox, a restricted working directory, and no general-purpose interpreters on the allowlist.
- In this project nothing is ever executed, so this is a model of the policy layer, not a hardened one.

## Repository layout

```text
include/            public headers
  util/             min_heap.h, lru_cache.h (mine); text and number helpers
  memory/           memory_index.h (AVL), memory_store.h, context_builder.h
  policy/           policy.h, policies.h, policy_chain.h, audit_log.h
  skills/           dep_graph.h, skill_index.h, skill_catalog.h
  harness/ tools/ json/ model/ core/    provided / carried-over code
src/                implementations (same sub-directories as include/)
skills/             sample skill library (SKILL.md files with front matter)
scripts/            scripted-model demo sessions
tests/
  final/            test_final.cpp: my tests for this project
  p2/ p3/           regression tests from the earlier projects
  e2e/              golden-output end-to-end sessions and runner script
bench/              avl_bench.cpp and the original unbalanced BST for comparison
docs/               design-log-final.md
reference/          instructor P2/P3 reference code (optional build)
```

## Notes and disclosures

- **P2/P3 code:** the carried-over P2 and P3 files are my own (the instructor references in `reference/` are an optional build and were not used).
- **Tools used:** Cluade AI for explaining concepts, Breaking down tasks and light debugging along with formatting the design log and ReadMe. (Because markdown is annoying)
- **Design log:** [`docs/design-log-final.md`](docs/design-log-final.md) holds the written analysis (LRU pointer updates, heap complexity, BST degeneration and the AVL fix, three-color DFS, index timings, threat model).
- **Bonus:** AVL balancing (spec §9).