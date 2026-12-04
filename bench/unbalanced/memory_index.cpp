// src/memory/memory_index.cpp — Spec §4.3.
//
// An (unbalanced) binary search tree keyed by MemoryRecord::id.
//
// Every operation is iterative. Memory ids arrive as 1, 2, 3, ..., so the
// tree degenerates into a right spine of height n; recursive insert, height
// or destructor would use n stack frames and could overflow the stack for
// very large n. Loops and an explicit std::vector stack avoid that.

#include "memory/memory_index.h"

#include <utility>
#include <vector>

MemoryIndex::~MemoryIndex() { clear(); }

bool MemoryIndex::insert(MemoryRecord rec) {
    // `link` points at the pointer that will hold the new node: it starts at
    // root_ and follows left/right fields until it reaches a null pointer.
    Node** link = &root_;
    while (*link != nullptr) {
        Node* cur = *link;
        if (rec.id == cur->rec.id) return false;           // duplicate id
        link = (rec.id < cur->rec.id) ? &cur->left : &cur->right;
    }
    Node* node = new Node;
    node->rec = std::move(rec);
    *link = node;
    ++count_;
    return true;
}

const MemoryRecord* MemoryIndex::find(std::uint64_t id) const {
    const Node* cur = root_;
    while (cur != nullptr) {
        if (id == cur->rec.id) return &cur->rec;
        cur = (id < cur->rec.id) ? cur->left : cur->right;
    }
    return nullptr;
}

bool MemoryIndex::remove(std::uint64_t id) {
    // Find the pointer (root_ or a parent's child field) that points at the
    // node to remove. Rewriting that one pointer splices the node out, and it
    // also handles "the node is the root" without a special case.
    Node** link = &root_;
    while (*link != nullptr && (*link)->rec.id != id) {
        link = (id < (*link)->rec.id) ? &(*link)->left : &(*link)->right;
    }
    if (*link == nullptr) return false;                    // not found

    Node* victim = *link;
    if (victim->left == nullptr) {
        *link = victim->right;                             // leaf or only a right child
        delete victim;
    } else if (victim->right == nullptr) {
        *link = victim->left;                              // only a left child
        delete victim;
    } else {
        // Two children: the in-order successor is the leftmost node of the
        // right subtree. It has no left child, but it may have a right child,
        // which takes the successor's old place.
        Node** succ_link = &victim->right;
        while ((*succ_link)->left != nullptr) succ_link = &(*succ_link)->left;
        Node* succ = *succ_link;
        *succ_link = succ->right;                          // splice the successor out
        victim->rec = std::move(succ->rec);                // copy its record into the victim's node
        delete succ;
    }
    --count_;                                              // exactly once per success
    return true;
}

std::size_t MemoryIndex::size() const noexcept { return count_; }

std::size_t MemoryIndex::height() const {
    // Iterative DFS carrying each node's depth; the answer is the max depth.
    std::size_t best = 0;
    std::vector<std::pair<const Node*, std::size_t>> stack;
    if (root_ != nullptr) stack.emplace_back(root_, 1);
    while (!stack.empty()) {
        auto [node, depth] = stack.back();
        stack.pop_back();
        if (depth > best) best = depth;
        if (node->left != nullptr) stack.emplace_back(node->left, depth + 1);
        if (node->right != nullptr) stack.emplace_back(node->right, depth + 1);
    }
    return best;
}

void MemoryIndex::for_each_in_order(const std::function<void(const MemoryRecord&)>& fn) const {
    // Iterative in-order traversal: go left as far as possible, visit, go right.
    std::vector<const Node*> stack;
    const Node* cur = root_;
    while (cur != nullptr || !stack.empty()) {
        while (cur != nullptr) {
            stack.push_back(cur);
            cur = cur->left;
        }
        cur = stack.back();
        stack.pop_back();
        fn(cur->rec);
        cur = cur->right;
    }
}

void MemoryIndex::clear() {
    // Free every node without recursion (explicit stack of nodes still to free).
    std::vector<Node*> stack;
    if (root_ != nullptr) stack.push_back(root_);
    while (!stack.empty()) {
        Node* n = stack.back();
        stack.pop_back();
        if (n->left != nullptr) stack.push_back(n->left);
        if (n->right != nullptr) stack.push_back(n->right);
        delete n;
    }
    root_ = nullptr;
    count_ = 0;
}
