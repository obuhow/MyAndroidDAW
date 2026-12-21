#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>

namespace dsp {

// Opaque, monotonically allocated tokens. A lookup copies shared ownership while
// holding the registry lock; engine work and eventual destruction happen unlocked.
template <typename T, typename Allocator = std::allocator<char>> class HandleRegistry final {
  public:
    using Token = std::uint64_t;

    explicit HandleRegistry(Allocator allocator = {}) : entries_(EntryAllocator(allocator)) {}

    Token insert(std::shared_ptr<T> value) {
        if (!value)
            return 0;
        std::lock_guard lock(mutex_);
        if (next_ == 0)
            return 0;
        const Token token = next_++;
        entries_.emplace(token, std::move(value));
        return token;
    }

    std::shared_ptr<T> acquire(Token token) const {
        if (token == 0)
            return {};
        std::lock_guard lock(mutex_);
        const auto it = entries_.find(token);
        return it == entries_.end() ? std::shared_ptr<T>{} : it->second;
    }

    void erase(Token token) {
        std::shared_ptr<T> retired;
        {
            std::lock_guard lock(mutex_);
            const auto it = entries_.find(token);
            if (it == entries_.end())
                return;
            retired = std::move(it->second);
            entries_.erase(it);
        }
    }

  private:
    using Entry = std::pair<const Token, std::shared_ptr<T>>;
    using EntryAllocator = typename std::allocator_traits<Allocator>::template rebind_alloc<Entry>;
    mutable std::mutex mutex_;
    std::map<Token, std::shared_ptr<T>, std::less<Token>, EntryAllocator> entries_;
    Token next_ = 1;
};

} // namespace dsp
