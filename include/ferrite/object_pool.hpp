#pragma once

#include <cstddef>
#include <memory>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace ferrite {

/// Fixed-capacity, single-threaded object pool backed by one contiguous
/// allocation and an intrusive free list.
///
/// * acquire/release are O(1) and never touch the global allocator.
/// * Memory is allocated once up front, so latency is deterministic.
/// * T must be trivially destructible: the pool does not track live objects
///   and therefore cannot run destructors for them at teardown.
template <typename T>
    requires std::is_trivially_destructible_v<T>
class ObjectPool {
public:
    explicit ObjectPool(std::size_t capacity)
        : slots_(capacity > 0 ? std::make_unique<Slot[]>(capacity)
                              : throw std::invalid_argument("ObjectPool capacity must be > 0")),
          capacity_(capacity) {
        for (std::size_t i = 0; i + 1 < capacity_; ++i) {
            slots_[i].next = &slots_[i + 1];
        }
        slots_[capacity_ - 1].next = nullptr;
        free_head_ = &slots_[0];
    }

    ObjectPool(const ObjectPool&) = delete;
    ObjectPool& operator=(const ObjectPool&) = delete;
    ObjectPool(ObjectPool&&) = delete;
    ObjectPool& operator=(ObjectPool&&) = delete;
    ~ObjectPool() = default;

    /// Constructs a T in a free slot. Returns nullptr when the pool is full.
    template <typename... Args>
    [[nodiscard]] T* acquire(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
        if (free_head_ == nullptr) [[unlikely]] {
            return nullptr;
        }
        Slot* slot = free_head_;
        free_head_ = slot->next;
        ++in_use_;
        return std::construct_at(reinterpret_cast<T*>(slot->storage), std::forward<Args>(args)...);
    }

    /// Returns an object previously obtained from acquire() to the pool.
    void release(T* object) noexcept {
        if (object == nullptr) {
            return;
        }
        std::destroy_at(object);
        auto* slot = reinterpret_cast<Slot*>(object);
        slot->next = free_head_;
        free_head_ = slot;
        --in_use_;
    }

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::size_t in_use() const noexcept { return in_use_; }
    [[nodiscard]] std::size_t available() const noexcept { return capacity_ - in_use_; }
    [[nodiscard]] bool full() const noexcept { return free_head_ == nullptr; }

private:
    union Slot {
        Slot* next;
        alignas(T) std::byte storage[sizeof(T)];
    };

    std::unique_ptr<Slot[]> slots_;
    Slot* free_head_{nullptr};
    std::size_t capacity_{0};
    std::size_t in_use_{0};
};

}  // namespace ferrite
