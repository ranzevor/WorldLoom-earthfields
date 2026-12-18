#pragma once
#include "basis.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <list>
#include <mutex>
#include <unordered_map>

namespace geography {
struct CacheKeyHash {
    std::size_t operator()(int id) const noexcept {return std::hash<int>{}(id);}
    std::size_t operator()(Word id) const noexcept {return std::hash<Word>{}(id);}
    std::size_t operator()(Tile key) const noexcept {
        const Word pair=(Word(U32(key.x))<<32)|U32(key.y);
        return std::hash<Word>{}(pair^(Word(U32(key.z))*0x9e3779b97f4a7c15ULL));
    }
};

// A cancelled producer may still own a nested computation needed by a
// different request. Only the last interested reader can abandon that work.
struct Production {
    inline static thread_local Production* top{};
    Production* parent;
    const std::atomic<unsigned>& readers;
    explicit Production(const std::atomic<unsigned>& count):parent(top),readers(count) {top=this;}
    Production(const Production&)=delete;
    Production& operator=(const Production&)=delete;
    ~Production() {top=parent;}
    static bool Shared() noexcept {
        for (auto* p=top;p;p=p->parent)
            if (p->readers.load(std::memory_order_acquire)>0) return true;
        return false;
    }
};

template<class Key,class Value>
class Window {
    using Handle=std::shared_ptr<const Value>;
    using List=std::list<Key>;
    using Clock=std::chrono::steady_clock;
    struct Flight {
        std::promise<Handle> result;
        std::shared_future<Handle> done=result.get_future().share();
        std::atomic<unsigned> readers{};
        bool demanded{};
        Word generation{};
    };
    struct Entry {
        Handle value;
        std::shared_ptr<Flight> work;
        typename List::iterator position{};
        std::size_t bytes{};
        unsigned tier{};
        bool expensive{};
    };
    std::mutex mutex_;
    const std::size_t reference_;
    std::size_t used_{};
    Word generation_{};
    // Background, ordinary and protected entries have separate recency lists.
    std::array<List,3> age_;
    std::array<std::size_t,3> weights_{};
    std::unordered_map<Key,Entry,CacheKeyHash> entries_;

    void Move(Entry& item,unsigned to) {
        weights_[item.tier]-=item.bytes;
        weights_[to]+=item.bytes;
        age_[to].splice(age_[to].begin(),age_[item.tier],item.position);
        item.tier=to;
    }
    void Evict(unsigned i) {
        auto& list=age_[i];
        auto it=entries_.find(list.back());
        used_-=it->second.bytes;
        weights_[i]-=it->second.bytes;
        entries_.erase(it);
        list.pop_back();
    }
    void Trim(std::size_t limit) {
        while (weights_[0]>limit/8) Evict(0);
        while (weights_[2]>limit*2/3) Move(entries_.at(age_[2].back()),1);
        while (used_>limit) Evict(!age_[0].empty()?0u:!age_[1].empty()?1u:2u);
    }
    Handle Wait(const std::shared_ptr<Flight>& job) {
        struct Borrow {
            Flight& flight;
            ~Borrow() {flight.readers.fetch_sub(1,std::memory_order_release);}
        } borrowed{*job};
        while (job->done.wait_for(std::chrono::milliseconds(3))!=std::future_status::ready) Checkpoint();
        Checkpoint();
        return job->done.get();
    }
public:
    explicit Window(std::size_t capacity):reference_(capacity){}
    void Reduce(unsigned percent) {
        std::lock_guard guard(mutex_);
        ++generation_;
        Trim(CacheLimit(reference_)*percent/100);
    }
    template<class Factory> Handle Get(const Key& key,Factory create,bool shared=false) {
        for (;;) {
            Checkpoint();
            const bool foreground=shared || !Background();
            std::shared_ptr<Flight> flight;
            bool producer=false;
            {
                std::lock_guard guard(mutex_);
                auto& item=entries_[key];
                if (item.value) {
                    auto value=item.value;
                    Move(item,foreground?(item.tier || item.expensive?2u:1u):item.tier);
                    Trim(CacheLimit(reference_));
                    return value;
                }
                if (item.work) {
                    flight=item.work;
                    flight->readers.fetch_add(1,std::memory_order_release);
                } else {
                    flight=item.work=std::make_shared<Flight>();
                    flight->generation=generation_;
                    producer=true;
                }
                flight->demanded|=foreground;
            }
            if (!producer) {
                try {return Wait(flight);}
                catch (const Cancelled&) {Checkpoint();continue;}
            }
            const auto start=Clock::now();
            Handle value;
            try {
                Production sharing(flight->readers);
                value=create();
                const auto cost=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
                const auto bytes=std::size_t(160)+value->BytesUsed();
                const bool expensive=cost>0 && std::size_t(cost)>=std::max(std::size_t{50},bytes/256);
                std::lock_guard guard(mutex_);
                if (flight->generation==generation_) {
                    auto& item=entries_.at(key);
                    const auto tier=!flight->demanded?0u:expensive?2u:1u;
                    age_[tier].push_front(key);
                    item={value,{},age_[tier].begin(),bytes,tier,expensive};
                    used_+=bytes;
                    weights_[tier]+=bytes;
                    Trim(CacheLimit(reference_));
                } else entries_.erase(key);
            } catch (...) {
                const auto failure=std::current_exception();
                {
                    std::lock_guard guard(mutex_);
                    const auto it=entries_.find(key);
                    if (it!=entries_.end() && it->second.work==flight) entries_.erase(it);
                }
                flight->result.set_exception(failure);
                std::rethrow_exception(failure);
            }
            flight->result.set_value(value);
            Checkpoint();
            return value;
        }
    }
};
} // namespace geography
