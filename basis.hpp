#pragma once

#include <worldloom/package/native_api.hpp>
#include <ground/v1.hpp>
#include <worldloom/sdk/v1/resources.hpp>
#include <worldloom/sdk/v1/workload.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <limits>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace geography {
using Byte=std::uint8_t;
using U32=std::uint32_t;
using Word=std::uint64_t;
using Bytes=std::vector<Byte>;
struct Failure:std::runtime_error {using std::runtime_error::runtime_error;};
struct Cancelled:Failure {Cancelled():Failure("采样任务已取消") {}};
void Checkpoint();
bool Background() noexcept;
void ReduceSurface(unsigned percent);
void ReduceTerrain(unsigned percent);
void ReducePaths(unsigned percent);
void ReducePlanet(unsigned percent);
struct Tile {
    int z{},x{},y{};
    auto operator<=>(const Tile&) const=default;
};
constexpr double pi=3.14159265358979323846;
constexpr double circumference=40030173.592;
struct Point {double x,y;};
struct Spectrum {
    double red{},green{},blue{},light{};
};
struct Elevation {
    double metres{},slope{},shore{};
    unsigned use{};
    bool marine{};
};
using surface_contract::Ground;
using surface_contract::Use;
using enum surface_contract::Use;
Word Encode(const Ground& ground) noexcept;

using Asset=worldloom::apps::sdk::ResourceViewV1;
bool Attach(const worldloom::package::native::Imports& host) noexcept;
Asset Resource(std::string_view name);
std::span<const Byte> Portion(const Asset& file,std::uint64_t offset,std::size_t count);
std::span<const Byte> Whole(std::string_view name);
std::size_t CacheLimit(std::size_t reference);
enum Origin :unsigned {
    Globe,ReliefFit,CoastalFit,WaterFit,RouteSurvey,SettlementFit,VegetationFit,ChannelFit
};
Ground Planet(double u,double v,bool overview=false);
double Height(double u,double v,bool overview=false);
unsigned WaterMask(double u,double v);
double LakeStage(double u,double v);

// Locality within a single surface build. No thread owns a resource or
// has to invoke an extension destructor after its module is retired.
struct Survey {
    struct Recent {int key=-1;std::shared_ptr<const void> page;};
    inline static thread_local Survey* current=nullptr;
    Survey* parent=current;
    std::array<Recent,4> heights{};
    std::shared_ptr<const void> row;
    double v=-1;
    Survey() {current=this;}
    ~Survey() {current=parent;}
    Survey(const Survey&)=delete;
    Survey& operator=(const Survey&)=delete;
};
inline void Mirror(int& x,int& y,int width) {
    y=((y%width)+width)%width;
    if (y>=width/2) {y=width-1-y;x+=width/2;}
    x=((x%width)+width)%width;
}
Spectrum Reflectance(double u,double v);
double Climate(double u,double v,unsigned kind);
std::shared_ptr<const class Model> ModelFor(Tile);
Ground Fit(double u,double v,double span);
inline double Wrap(double longitude) {
    return longitude-360.*std::floor((longitude+180.)/360.);
}
inline double North(Tile key) {return 90.-key.y*360./(1<<key.z);}
inline double West(Tile key) {return key.x*360./(1<<key.z)-180.;}
} // namespace geography
