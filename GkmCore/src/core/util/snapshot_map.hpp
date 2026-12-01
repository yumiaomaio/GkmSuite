#pragma once
#include <unordered_map>
#include <functional>
#include <utility>

template<typename T>
class SnapshotMap {
public:
    using Map = std::unordered_map<void*, T>;

    void Save(void* key, const T& value) {
        data.insert_or_assign(key, value);
    }

    void SaveIfMissing(void* key, const T& value) {
        data.try_emplace(key, value);
    }

    // When clearState is false, entries failing restoreFn are erased; when true, drains the map first.
    std::pair<size_t, size_t> Restore(
        const std::function<bool(void*, T&)>& restoreFn,
        bool clearState
    ) {
        Map copy;
        if (clearState) copy.swap(data);
        else copy = data;

        size_t restored = 0, skipped = 0;
        for (auto& [key, val] : copy) {
            if (restoreFn(key, val)) ++restored;
            else {
                ++skipped;
                if (!clearState) data.erase(key);
            }
        }
        return {restored, skipped};
    }

    void Prune(std::function<bool(void*, T&)> aliveFn) {
        std::erase_if(data, [&](const auto& pair) {
            return !aliveFn(pair.first, const_cast<T&>(pair.second));
        });
    }

    bool Contains(void* key) const { return data.contains(key); }
    void Clear() { data.clear(); }
    size_t Size() const { return data.size(); }
    bool Empty() const { return data.empty(); }

    Map Take() { Map out; out.swap(data); return out; }

private:
    Map data;
};
