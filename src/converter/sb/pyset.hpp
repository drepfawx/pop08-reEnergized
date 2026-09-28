// pyset.hpp -- CPython 3.12 set iteration order for int keys (Objects/setobject.c), because
// s5_build's retail-copy choice depends on the order Python iterates a set of ids: equally good
// retail copies are taken first-come, and the deployed forges were built with that order.
// Only what s5 uses: add(), |= (set_merge), iteration. hash(int) == int for our range.
#pragma once
#include <cstdint>
#include <vector>

namespace pop::sb {

class PySet {
public:
    PySet() : table_(8), mask_(7) {}

    void add(uint64_t key) { add_entry(key); }

    // `a |= b` (set_update_internal -> set_merge)
    void merge(const PySet& o) {
        if (o.used_ == 0) return;
        if ((fill_ + o.used_) * 5 >= mask_ * 3) resize((used_ + o.used_) * 2);
        if (fill_ == 0 && mask_ == o.mask_ && o.fill_ == o.used_) {
            table_ = o.table_;
            fill_ = o.fill_;
            used_ = o.used_;
            return;
        }
        if (fill_ == 0) {
            for (const Slot& e : o.table_)
                if (e.used) insert_clean(table_, mask_, e.key);
            fill_ = o.used_;
            used_ = o.used_;
            return;
        }
        for (const Slot& e : o.table_)
            if (e.used) add_entry(e.key);
    }

    std::vector<uint64_t> order() const {
        std::vector<uint64_t> r;
        for (const Slot& e : table_) if (e.used) r.push_back(e.key);
        return r;
    }
    size_t size() const { return used_; }

private:
    struct Slot { uint64_t key = 0; bool used = false; };
    static constexpr size_t LINEAR_PROBES = 9;
    static constexpr int PERTURB_SHIFT = 5;
    std::vector<Slot> table_;
    size_t mask_;
    size_t fill_ = 0, used_ = 0;

    static void insert_clean(std::vector<Slot>& t, size_t mask, uint64_t key) {
        size_t perturb = static_cast<size_t>(key);
        size_t i = static_cast<size_t>(key) & mask;
        for (;;) {
            if (!t[i].used) { t[i] = {key, true}; return; }
            if (i + LINEAR_PROBES <= mask) {
                for (size_t j = 1; j <= LINEAR_PROBES; ++j)
                    if (!t[i + j].used) { t[i + j] = {key, true}; return; }
            }
            perturb >>= PERTURB_SHIFT;
            i = (i * 5 + 1 + perturb) & mask;
        }
    }

    void resize(size_t minused) {
        size_t newsize = 8;
        while (newsize <= minused) newsize <<= 1;
        std::vector<Slot> nt(newsize);
        size_t nmask = newsize - 1;
        for (const Slot& e : table_)
            if (e.used) insert_clean(nt, nmask, e.key);
        table_.swap(nt);
        mask_ = nmask;
        fill_ = used_;
    }

    void add_entry(uint64_t key) {
        size_t perturb = static_cast<size_t>(key);
        size_t i = static_cast<size_t>(key) & mask_;
        for (;;) {
            size_t probes = (i + LINEAR_PROBES <= mask_) ? LINEAR_PROBES : 0;
            size_t k = i;
            for (size_t n = 0; n <= probes; ++n, ++k) {
                if (!table_[k].used) {
                    table_[k] = {key, true};
                    ++fill_;
                    ++used_;
                    if (fill_ * 5 < mask_ * 3) return;
                    resize(used_ > 50000 ? used_ * 2 : used_ * 4);
                    return;
                }
                if (table_[k].key == key) return;
            }
            perturb >>= PERTURB_SHIFT;
            i = (i * 5 + 1 + perturb) & mask_;
        }
    }
};

}  // namespace pop::sb
