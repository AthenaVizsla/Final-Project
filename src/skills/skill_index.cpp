// src/skills/skill_index.cpp — YOU IMPLEMENT. Spec §6.3.

#include "skills/skill_index.h"
#include "util/min_heap.h"
#include "util/text.h"

#include <utility>

void SkillIndex::add(std::size_t doc_id, std::string_view text) {
    for (const std::string& word : unique_tokens(text)){
        std::vector<std::size_t>& list = postings_[word];
        if (list.empty() || list.back() != doc_id){
            list.push_back(doc_id);
        }
    }
}

const std::vector<std::size_t>* SkillIndex::postings(std::string_view word) const {
    auto it = postings_.find(std::string(word));
    return it == postings_.end() ? nullptr : &it->second;
}

std::size_t SkillIndex::word_count() const noexcept {
    return postings_.size();
}

std::vector<std::size_t> SkillIndex::search(std::string_view query, std::size_t k) const {
    if(k == 0){
        return{};
    }

    std::unordered_map<std::size_t, std::size_t> score;
    for(const std::string& word : unique_tokens(query)){
        auto it = postings_.find(word);
        if(it == postings_.end()){
            continue;
        }
        for(std::size_t doc : it->second){
            ++score[doc];
        }
    }
    if(score.empty()){
        return {};
    }

    using Entry = std::pair<std::size_t, std::size_t>;
    std::vector<Entry> entries;
    entries.reserve(score.size());

    for(const auto& kv : score){
        entries.emplace_back(kv.second, kv.first);
    }

    auto worse = [](const Entry& a, const Entry& b){
        if(a.first != b.first){
            return a.first < b.first;
        }
        return a.second > b.second;
    };

    std::vector<std::size_t> out;
    for(const Entry& e : top_k(entries, k, worse)){
        out.push_back(e.second);
    }
    return out;
}
