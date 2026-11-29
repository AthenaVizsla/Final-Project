// src/skills/dep_graph.cpp — YOU IMPLEMENT. Spec §6.2.

#include "skills/dep_graph.h"

#include <algorithm>
#include <utility>

bool DepGraph::add_node(const std::string& name) {
    return requires_.emplace(name, std::vector<std::string>{}).second;
}

bool DepGraph::add_edge(const std::string& from, const std::string& to) {
    auto it = requires_.find(from);
    if (it == requires_.end()){
        return false; 
    }                  
    std::vector<std::string>& reqs = it->second;
    if (std::find(reqs.begin(), reqs.end(), to) != reqs.end()){
        return false;  
    } 
    reqs.push_back(to);
    required_by_[to].push_back(from);
    return true;
}

bool DepGraph::has_node(const std::string& name) const {
    return requires_.find(name) != requires_.end();
}

std::size_t DepGraph::node_count() const noexcept {
   return requires_.size();
}

const std::vector<std::string>& DepGraph::requirements(const std::string& name) const {
    static const std::vector<std::string> kNone;
    auto it = requires_.find(name);
    return it == requires_.end() ? kNone : it->second;
}

bool DepGraph::order_from(const std::string& root, std::vector<std::string>* out,
                          std::string* error) const {
        if (!has_node(root)){
        *error = "unknown: " + root;
        return false;
    }

    enum { kGray = 1, kBlack = 2 };
    std::unordered_map<std::string, int> color;

    std::vector<std::string> path;
    std::vector<std::size_t> next_edge;
    std::vector<std::string> order;

    path.push_back(root);
    next_edge.push_back(0);
    color[root] = kGray;

    while (!path.empty()){
        const std::string& node = path.back();
        const std::vector<std::string>& reqs = requires_.find(node)->second;
        std::size_t i = next_edge.back();

        if (i == reqs.size()){                    
            color[node] = kBlack;
            order.push_back(node);                  
            path.pop_back();
            next_edge.pop_back();
            continue;
        }

        ++next_edge.back();
        const std::string& x = reqs[i];            

        if (!has_node(x)){                         
            *error = "missing: " + x + " (required by " + node + ")";
            return false;
        }
        auto c = color.find(x);
        int  state = (c == color.end()) ? 0 : c->second;
        if (state == kGray){                      
            std::size_t start = 0;
            while (path[start] != x) ++start;
            std::string msg = "cycle: ";
            for (std::size_t j = start; j < path.size(); ++j) msg += path[j] + " -> ";
            msg += x;
            *error = msg;
            return false;
        }
        if (state == 0){                           
            std::string next = x;                   
            color[next] = kGray;
            path.push_back(std::move(next));
            next_edge.push_back(0);
        }
    }

    *out = std::move(order);
    return true;
}

std::vector<std::string> DepGraph::dependents(const std::string& name) const {
        std::vector<std::string> result;
    std::unordered_map<std::string, bool> seen;
    seen[name] = true;                              

    std::vector<std::string> level{name};
    while (!level.empty()){
        std::vector<std::string> next;
        for (const std::string& n : level){
            auto it = required_by_.find(n);
            if (it == required_by_.end()) continue;
            for (const std::string& parent : it->second){
                if (seen.emplace(parent, true).second){
                    next.push_back(parent);
                } 
            }
        }
        std::sort(next.begin(), next.end());        
        result.insert(result.end(), next.begin(), next.end());
        level = std::move(next);
    }
    return result;
}
