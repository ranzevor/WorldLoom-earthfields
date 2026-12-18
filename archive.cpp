#include "window.hpp"
#include <worldloom/package/native_api.hpp>
#include <atomic>
#include <chrono>

namespace geography {
namespace {
std::atomic<const worldloom::apps::sdk::ResourceStoreV1*> resources{};
std::atomic<const worldloom::apps::sdk::DeviceMemoryV1*> device{};
std::atomic<const worldloom::apps::sdk::WorkloadV1*> workload{};
std::atomic<const surface_contract::CodecV1*> codec{};
void Activity(worldloom::apps::sdk::WorkActivity phase) noexcept {
    using State=worldloom::apps::sdk::WorkActivity;
    if (phase==State::Active) return;
    const unsigned percent=phase==State::Released?0u:phase==State::Idle?58u:23u;
    ReduceSurface(percent);
    ReduceTerrain(percent);
    ReducePaths(percent);
    ReducePlanet(percent);
}
}

bool Attach(const worldloom::package::native::Imports& host) noexcept {
    using namespace worldloom::apps::sdk;
    const auto* store=host.Find<ResourceStoreV1>("host","resources.v1");
    const auto* memory=host.Find<DeviceMemoryV1>("host","device-memory.v1");
    const auto* task=host.Find<WorkloadV1>("host","workload.v1");
    if (!store || !store->open || !memory || !memory->read || !task ||
        !task->listen || !task->cancelled || !task->priority) return false;
    const auto* contract=host.Find<surface_contract::CodecV1>("contract",surface_contract::service);
    if (!contract || !contract->encode) return false;
    codec.store(contract);
    workload.store(task);
    task->listen(task->context,Activity);
    resources.store(store);device.store(memory);
    return true;
}

Word Encode(const Ground& ground) noexcept {
    return codec.load(std::memory_order_acquire)->encode(ground);
}
void Checkpoint() {
    const auto* task=workload.load(std::memory_order_relaxed);
    if (task && task->cancelled() && !Production::Shared()) throw Cancelled();
}
bool Background() noexcept {
    const auto* task=workload.load(std::memory_order_relaxed);
    return task && task->priority()==worldloom::apps::sdk::WorkPriority::Background;
}
Asset Resource(std::string_view name) {
    const auto* store=resources.load();
    if (!store) throw Failure("作品的本地资源包未绑定");
    auto asset=store->Find(name);
    if (!asset.bytes) throw Failure("缺少地理资源 "+std::string(name));
    return asset;
}
std::span<const Byte> Portion(const Asset& file,std::uint64_t offset,std::size_t count) {
    const auto view=file.Slice(offset,count);
    if (view.size()!=count) throw Failure("无法读取地理资源区间");
    return view;
}
std::span<const Byte> Whole(std::string_view name) {
    const auto resource=Resource(name);
    return Portion(resource,0,static_cast<std::size_t>(resource.bytes));
}

std::size_t CacheLimit(std::size_t reference) {
    using Clock=std::chrono::steady_clock;
    static std::atomic<long long> next{};
    static std::atomic<unsigned> percent{100};
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
    auto deadline=next.load(std::memory_order_relaxed);
    if (deadline<=now && next.compare_exchange_strong(deadline,now+1500)) {
        const auto* memory=device.load(std::memory_order_relaxed);
        if (memory) {
            const auto [total,available]=memory->read();
            constexpr auto gib=std::uint64_t(1)<<30;
            unsigned target=!total?100:total<5*gib?45:total<9*gib?75:total<20*gib?100:total<40*gib?135:160;
            if (total) {
                if (available<gib/2 || available<total/24) target=25;
                else if (available<gib || available<total/12) target=std::min(target,45u);
                else if (available<2*gib) target=std::min(target,75u);
            }
            const auto prior=percent.load();
            percent.store(std::min(prior+10,target));
        }
    }
    return reference*percent.load(std::memory_order_relaxed)/100;
}
} // namespace geography
