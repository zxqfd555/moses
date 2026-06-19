#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace NMoses {
    // An indexed binary min-heap over (key, node) with in-place decrease-key. Each node
    // owns at most one slot, located in O(1) via Pos_, so lowering a node's key is a sift
    // rather than a duplicate push — the heap stays small and never yields a stale pop
    // (unlike a std::priority_queue with lazy deletion). Ties are broken by node id, giving
    // a total, deterministic pop order that matches std::priority_queue<pair, greater<>>
    // (so callers that depend on tie-break, e.g. predecessor choice on equal-cost paths,
    // stay bit-identical).
    //
    // Reset is generation-stamped, NOT O(n) clearing: Begin() bumps Gen_ and clears the
    // heap array; Pos_[node] counts as live only while Stamp_[node] == Gen_. The n-sized
    // maps are zeroed once at EnsureSize and then reused across many runs on the same graph
    // for free — important when a run settles only a fraction of the nodes.
    class TIndexedMinHeap {
    public:
        // Size the per-node maps to `n` (no-op if already that size). Call before Begin().
        void EnsureSize(size_t n) {
            if (Pos_.size() == n) {
                return;
            }
            Pos_.assign(n, 0);
            Stamp_.assign(n, 0);
            Gen_ = 0;
        }

        // Start a fresh run: O(1) logical clear (stale stamps now read as "not present").
        void Begin() {
            ++Gen_;
            Heap_.clear();
        }

        bool Empty() const { return Heap_.empty(); }

        // Insert `node` with `key`, or lower its key if already queued (never raises it).
        // Both cases are one sift-up of the new (key, node): for a decrease the node's old
        // slot is the starting hole, for an insert it's a fresh slot at the end. The new
        // item is carried in a register and written exactly once (at the settling hole) —
        // no pre-write of the key and no re-read of the slot.
        void PushOrDecrease(uint32_t node, double key) {
            if (Stamp_[node] == Gen_) {  // already queued -> decrease-key in place
                const size_t i = Pos_[node];
                if (key < Heap_[i].first) {
                    SiftUp(i, {key, node});
                }
            } else {  // new -> grow by one slot and bubble up into it
                Stamp_[node] = Gen_;
                Heap_.emplace_back();  // placeholder hole, overwritten by the sift
                SiftUp(Heap_.size() - 1, {key, node});
            }
        }

        // Remove and return the node with the smallest (key, node): move the last element
        // into the root hole and sift it down until it is no heavier than both children.
        uint32_t PopMin() {
            const uint32_t top = Heap_.front().second;
            Stamp_[top] = 0;  // no longer present (0 never equals a live Gen_ >= 1)
            const TItem last = Heap_.back();
            Heap_.pop_back();
            if (!Heap_.empty()) {
                Place(0, last);
                SiftDown(0);
            }
            return top;
        }

    private:
        using TItem = std::pair<double, uint32_t>;  // (key, node)

        static bool Lighter(const TItem& a, const TItem& b) {
            return a.first < b.first || (a.first == b.first && a.second < b.second);
        }

        void Place(size_t i, const TItem& it) {
            Heap_[i] = it;
            Pos_[it.second] = static_cast<uint32_t>(i);
        }

        // Sift `it` up from a hole at `hole`: slide heavier parents down into the hole until
        // `it` is no lighter than the parent, then settle it (the only write of `it`).
        void SiftUp(size_t hole, const TItem& it) {
            while (hole > 0) {
                const size_t parent = (hole - 1) / 2;
                if (!Lighter(it, Heap_[parent])) {
                    break;
                }
                Place(hole, Heap_[parent]);  // pull the heavier parent down into the hole
                hole = parent;
            }
            Place(hole, it);
        }

        void SiftDown(size_t i) {
            const TItem it = Heap_[i];
            const size_t m = Heap_.size();
            while (true) {
                const size_t l = 2 * i + 1, r = 2 * i + 2;
                size_t best = i;
                TItem bestItem = it;
                if (l < m && Lighter(Heap_[l], bestItem)) {
                    best = l;
                    bestItem = Heap_[l];
                }
                if (r < m && Lighter(Heap_[r], bestItem)) {
                    best = r;
                    bestItem = Heap_[r];
                }
                if (best == i) {
                    break;
                }
                Place(i, Heap_[best]);  // promote the lighter child into the hole
                i = best;
            }
            Place(i, it);
        }

        std::vector<TItem> Heap_;     // binary heap, Heap_[0] is the min
        std::vector<uint32_t> Pos_;   // node -> its index in Heap_ (valid iff stamped)
        std::vector<uint64_t> Stamp_; // node -> Gen_ when currently present
        uint64_t Gen_ = 0;
    };
} // namespace NMoses
