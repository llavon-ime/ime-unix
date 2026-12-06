#pragma once

#include <algorithm>
#include <iterator>
#include <vector>

namespace llavon::ime {

// 關閉 她 / 它 / 牠 (shared with the Windows service): move the best-ranked
// candidate other than these three to the front of each model list. Every
// other candidate keeps its relative rank, including the model's original top.
inline void apply_pronoun_variant_preference(std::vector<std::vector<char32_t>>& candidates) {
    for (auto& list : candidates) {
        const auto preferred = std::ranges::find_if(list, [](char32_t character) {
            return character != U'她' && character != U'它' && character != U'牠';
        });
        if (preferred != list.end()) std::rotate(list.begin(), preferred, std::next(preferred));
    }
}

}  // namespace llavon::ime
