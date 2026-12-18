#include "basis.hpp"
#include <worldloom/sdk/v1/calculation.hpp>
#include <worldloom/sdk/v1/raster.hpp>

#include <array>
#include <span>
#include <string_view>

namespace worldloom::apps::computation {
namespace {
namespace native=worldloom::package::native;
using Scalar=Provider::Scalar;

class Grid {
    RasterField field_;
    std::string issue_;
public:
    explicit Grid(std::string_view name) {
        const auto source=geography::Whole(name);
        const std::string_view dataset(reinterpret_cast<const char*>(source.data()),source.size());
        core::Value raster;
        core::Value::Object info;
        if (core::ParseJson(dataset,raster)!=core::JsonError::NONE)
            issue_="无法解析地球格网";
        else if (!field_.Load(raster,"sphere",info,issue_) && issue_.empty())
            issue_="地球格网缺少有效的量化表";
    }
    double Annual(double u,double v) const {
        if (!issue_.empty()) throw geography::Failure(issue_);
        double result=0.;
        for (int m=0;m<12;m++) result+=field_.Read(u-std::floor(u),v,core::i64(std::llround(360.+m*8765.8128/12.)));
        return result/12.;
    }
    bool Read(double u,double v,core::i64 t,double offset,Scalar& result,std::string& error) const {
        if (!issue_.empty()) {error=issue_;return false;}
        result=Scalar(field_.Read(u-std::floor(u),v,t)+offset);
        if (typed::Valid(result)) return true;
        error="读数超出连续场数值范围";
        return false;
    }
};

const std::array<Grid,2>& Grids() {
    static const std::array<Grid,2> grids{Grid("normal_t.grid"),Grid("rain.grid")};
    return grids;
}

bool Sample(std::span<const Scalar> args,Scalar& result,std::string& error) {
    core::i64 time{},series{};
    if (!std::all_of(args.begin(),args.end(),[](const Scalar& a){return a.IsNumeric() && typed::Valid(a);}) ||
        !typed::Integer(args[2],time) || !typed::Integer(args[3],series) || series<0 || series>8 ||
        typed::Real(args[1])<0 || typed::Real(args[1])>1) {
        error="请提供球面坐标、整数时刻和有效的格网编号";
        return false;
    }
    const double u=typed::Real(args[0]),v=typed::Real(args[1]),shift=typed::Real(args[4])*typed::Real(args[5]);
    if (series!=1 && series!=2) {
        try {
            double value{};
            if (series==0 || series==8) value=geography::Planet(u,v,series==8).metres;
            else if (series==3) value=double(geography::WaterMask(u,v));
            else {
                const auto sample=geography::Reflectance(u,v);
                value=series==4?sample.red:series==5?sample.green:series==6?sample.blue:sample.light;
            }
            result=Scalar(value+shift);
            return typed::Valid(result);
        } catch (const std::exception& e) {
            error=e.what();
            return false;
        }
    }
    try {
        return Grids()[std::size_t(series-1)].Read(u,v,time,shift,result,error);
    } catch (const std::exception& e) {error=e.what();return false;}
}

bool Basis(std::span<const Scalar> args,Scalar& result,std::string& error) {
    if (args.size()!=3 || !std::all_of(args.begin(),args.end(),[](const auto& a){return a.IsNumeric() && typed::Valid(a);}) ||
        typed::Real(args[2])<=0 || typed::Real(args[2])>1 || typed::Real(args[1])<0 || typed::Real(args[1])>1) {
        error="需要球面位置和归一化经度跨度";
        return false;
    }
    try {
        const auto field=geography::Fit(typed::Real(args[0]),typed::Real(args[1]),typed::Real(args[2]));
        result=Scalar(core::i64(geography::Encode(field)));
        return true;
    } catch (const std::exception& e) {
        error=e.what();
        return false;
    }
}

constexpr Provider gridProvider{6,nullptr,Sample};
constexpr Provider basisProvider{3,nullptr,Basis};
constexpr native::Service capabilities[]{
    native::Provide("calculation","earthfields.grid.v2",gridProvider),
    native::Provide("calculation","earthfields.basis.v3",basisProvider)
};
constexpr auto extension=native::Publish(WORLDLOOM_EXTENSION_ID,WORLDLOOM_EXTENSION_VERSION,capabilities);
} // namespace

WORLDLOOM_NATIVE_ENTRY const native::Exports* WORLDLOOM_NATIVE_CALL worldloom_extension_v1(
        const native::Imports* host) noexcept {
    return native::Compatible(host) && geography::Attach(*host)?&extension:nullptr;
}
} // namespace worldloom::apps::computation

double geography::Climate(double u,double v,unsigned kind) {
    using namespace worldloom::apps::computation;
    return Grids().at(kind-1).Annual(u,v);
}
