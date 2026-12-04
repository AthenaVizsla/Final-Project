// src/memory/memory_index.cpp — YOU IMPLEMENT. Spec §4.3.

#include "memory/memory_index.h"

#include <algorithm>
#include <utility>


int MemoryIndex::balance_of(const Node* n) {
    return n == nullptr ? 0 : height_of(n->left) - height_of(n->right);
}

void MemoryIndex::update_height(Node* n) {
    n->height = 1 + std::max(height_of(n->left), height_of(n->right));
}

MemoryIndex::Node* MemoryIndex::rotate_left(Node* x) {
    Node* y = x->right;
    x->right = y->left;
    y->left = x;
    update_height(x);
    update_height(y);
    return y;
}

MemoryIndex::Node* MemoryIndex::rotate_right(Node* y) {
    Node* x = y->left;
    y->left = x->right;
    x->right = y;
    update_height(y);
    update_height(x);
    return x;
}


MemoryIndex::Node* MemoryIndex::rebalance(Node* n) {
    update_height(n);
    const int bal = balance_of(n);

    if (bal > 1) {                                  
        if (balance_of(n->left) < 0) {               
            n->left = rotate_left(n->left);
        }
        return rotate_right(n);                      
    }
    if (bal < -1) {                                 
        if (balance_of(n->right) > 0) {              
            n->right = rotate_right(n->right);
        }
        return rotate_left(n);                       
    }
    return n;                                        
}


MemoryIndex::Node* MemoryIndex::insert_node(Node* n, MemoryRecord& rec, bool* inserted) {
    if (n == nullptr) {
        Node* fresh = new Node;                      
        fresh->rec = std::move(rec);
        *inserted = true;
        return fresh;
    }
    if (rec.id == n->rec.id) {
        *inserted = false;                          
        return n;
    }
    if (rec.id < n->rec.id){
         n->left  = insert_node(n->left,  rec, inserted);
    }
    else{
         n->right = insert_node(n->right, rec, inserted);
    }                   
    return *inserted ? rebalance(n) : n;
}

MemoryIndex::Node* MemoryIndex::remove_min(Node* n) {
    if (n->left == nullptr) {
        Node* right = n->right;
        delete n;
        return right;
    }
    n->left = remove_min(n->left);
    return rebalance(n);
}

MemoryIndex::Node* MemoryIndex::remove_node(Node* n, std::uint64_t id, bool* removed) {
    if (n == nullptr) return nullptr;                

    if (id < n->rec.id) {
        n->left = remove_node(n->left, id, removed);
    } else if (id > n->rec.id) {
        n->right = remove_node(n->right, id, removed);
    } else {
        *removed = true;
        if (n->left == nullptr) {                    
            Node* right = n->right;
            delete n;
            return right;
        }
        if (n->right == nullptr) {                   
            Node* left = n->left;
            delete n;
            return left;
        }

        Node* succ = n->right;
        while (succ->left != nullptr) succ = succ->left;
        n->rec = std::move(succ->rec);
        n->right = remove_min(n->right);
    }
    return *removed ? rebalance(n) : n;
}




MemoryIndex::~MemoryIndex() {
    clear();
}

bool MemoryIndex::insert(MemoryRecord rec) {
    bool inserted = false;
    root_ = insert_node(root_, rec, &inserted);
    if (inserted){
        ++count_;
    }
    return inserted;
}

const MemoryRecord* MemoryIndex::find(std::uint64_t id) const {
    const Node* cur = root_;
    while (cur != nullptr){
        if (id == cur->rec.id){
            return &cur->rec;
        }
        cur = (id < cur->rec.id) ? cur->left : cur->right;
    }
    return nullptr;
}

bool MemoryIndex::remove(std::uint64_t id) {
    bool removed = false;
    root_ = remove_node(root_, id, &removed);
    if (removed){
        --count_;
    }
    return removed;
}

std::size_t MemoryIndex::size() const noexcept { return count_; }

std::size_t MemoryIndex::height() const {
    return static_cast<std::size_t>(height_of(root_));
}

void MemoryIndex::in_order(const Node* n,
                           const std::function<void(const MemoryRecord&)>& fn) {
    if (n == nullptr){
        return;
    } 
    in_order(n->left, fn);
    fn(n->rec);
    in_order(n->right, fn);
}


void MemoryIndex::for_each_in_order(const std::function<void(const MemoryRecord&)>& fn) const {
    in_order(root_, fn);
}

void MemoryIndex::destroy(Node* n) {
    if (n == nullptr){
        return;
    } 
    destroy(n->left);
    destroy(n->right);
    delete n;
}

void MemoryIndex::clear() {
    destroy(root_);
    root_ = nullptr;
    count_ = 0;
}
