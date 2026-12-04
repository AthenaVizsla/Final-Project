# Final Project Design Log
**Author:** Athena Larson · **P2 code used:** my own · **P3 code used:** my own
**Tools used:** Cluade AI for explaining concepts, Breaking down tasks and light debugging along with formatting the design log and ReadMe. (Because markdown is annoying)

## 1. LRU cache: why get and put are O(1)
A hash map finds a key's node, and a doubly linked list keeps recency order (head = most recent).

**(a) `get` hit on a middle node n** (neighbours p = n->prev, q = n->next, old head h). `unlink(n)` does `p->next = q` and `q->prev = p`; `head_` and `tail_` stay unchanged because n is in the middle. `push_front(n)` does `n->prev = nullptr`, `n->next = h`, `h->prev = n` and `head_ = n`. That is six pointer writes and one hash lookup.

**(b) `put` of a new key into a full cache.** The victim is `tail_`. `unlink(victim)` sets `victim->prev->next = nullptr` and `tail_ = victim->prev`. I read `victim->key` and erase it from the map *before* `delete victim`. Then `push_front(new)` does the same four writes as above, and `map_[key] = new`.

Both operations are a fixed number of pointer writes plus a hash lookup, which is O(1) on average. Nothing walks the list; a singly linked list would need an O(n) search for the predecessor, which is why this one is doubly linked.

## 2. Heap and top_k
`top_k` keeps a min-heap of at most k items (the worst of the best k is at the root). Each of the n items costs one `top()` comparison and, if it beats the root, one pop and one push, each O(log k). Emptying the heap at the end costs k pops, O(k log k). The total is O(n log k + k log k) = O(n log k), whereas sorting everything is O(n log n). Measured on 100,000 random ints with k = 10: **`top_k` 8.9 ms vs `std::sort` 67.8 ms**. A comparison-counting test (n = 10,000, k = 5) stays under 6n, ruling out a hidden full sort.

## 3. BST height, and the AVL fix (bonus)
**Before.** Ids arrive in increasing order, so each new id goes right of the rightmost node and the plain BST becomes a linked list. Measured with `bench/avl_bench.cpp` (`-O2`, no sanitizers): **10,000 sequential ids gave height 10,000, 61 ms to insert and 73 ms to `find` them all; 50,000 ids took 1.56 s and 1.99 s.** The same ids shuffled gave height 33 and 0.9 ms to insert, so the problem is the input order, not the tree.

**After.** `MemoryIndex` is now an AVL tree: each `Node` stores a `height`, and `insert`/`remove` rebalance every node on the way back up. If a node's subtree heights differ by 2, a single rotation fixes the left-left and right-right cases, and the left-right and right-left cases first rotate the child, then the node. The public interface did not change. Results: **10,000 sequential ids give height 14 (insert 0.76 ms, find 0.08 ms); 50,000 give height 16 (4.6 ms, 0.68 ms)**. That is under the 1.44·log₂ n bound and 80× to nearly 3,000× faster. The cost is a small slowdown on random input: 50,000 shuffled inserts went from 6.2 ms to 11.6 ms and removes from 6.8 ms to 9.0 ms, because rotations and height updates do extra work. Recursion is now safe, since its depth equals the height (about 16), so the destructor and helpers are recursive.

**Testing.** A height bound alone is too weak: a version whose `remove` never rebalanced still passed it. A test-only `friend` helper now checks the real invariants (BST order, stored heights, balance factors within ±1, node count) after each of 8,000 random operations, and three deliberately broken versions each fail.

## 4. Three colors in DFS
Gray means "on the current DFS path"; black means "finished". A back edge to a gray node is a cycle, while an edge to a black node is legal. A two-color (visited / not visited) DFS cannot tell these apart. Take the acyclic diamond `a>b, a>c, b>d, c>d`. The DFS goes a → b → d, returns, then goes a → c. The edge c → d reaches an already *visited* node, so a two-color version would report a cycle that does not exist; with three colors d is black and simply skipped. For a real cycle (`a>b, b>c, c>b`) the edge c → b hits a gray node on the path `a b c`, giving `cycle: b -> c -> b`.

## 5. Inverted index vs. linear scan
2-word queries, 30 words per document drawn from a 400-word vocabulary, averaged over 100 queries per size:

| documents | index (ms/query) | linear (ms/query) | speedup |
|---|---|---|---|
| 100 | 0.042 | 8.29 | 196× |
| 1,000 | 0.167 | 81.8 | 490× |
| 5,000 | 0.780 | 405.7 | 520× |

The linear scan re-tokenizes every document (50× more documents, 49× more time); the index only walks the query words' posting lists. The index also slows down (about 18×), because with a fixed vocabulary each posting list grows with the collection, but it never re-reads documents, so the speedup widens.

## 6. Threat model
The default chain blocks shell injection and chaining (the pattern policy rejects `; | & \` $( > <`, `rm -rf` and `sudo`), programs outside the allowlist and runaway loops (5 commands per 60 s), and makes a human confirm `git`, `make`, `g++` and `python3`. It does **not** sandbox what an allowed program does. `python3 -c "..."` contains none of the forbidden substrings and can read or delete any file or open network connections; `make` and `g++` can also run arbitrary commands. The pattern list is a substring blacklist, so anything avoiding those strings gets through, and the scheme relies on the person reading each confirmation. Real isolation needs a sandbox, a restricted directory, and no general-purpose interpreters on the allowlist.

## 7. What I would design differently
I would have the rate limiter return the time until the next slot frees, so a denial could say when to retry.