// This file is part of MultiPad4. See License.txt for distribution terms.
#pragma once

#include <any>
#include <map>

namespace Lexilla {

class LexerCheckpointCache {
    std::map<Sci_PositionU, std::any> states;
public:
    void Invalidate(Sci_PositionU start) {
        states.erase(states.lower_bound(start), states.end());
    }
    template<class T> const T *Before(Sci_PositionU start, Sci_PositionU &position) const {
        auto it = states.lower_bound(start);
        if (it == states.begin()) return nullptr;
        --it;
        position = it->first;
        return std::any_cast<T>(&it->second);
    }
    template<class T> void Store(Sci_PositionU position, const T &state) {
        // Keep the most recent region bounded; older regions use normal backtracking.
        states.insert_or_assign(position, state);
        if (states.size() > 256) states.erase(states.begin());
    }
};

}
