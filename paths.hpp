#pragma once
#include "basis.hpp"
#include <functional>

namespace geography {
enum Feature :unsigned {Drain=1,Canal,Highway,Road,Tracks,Footprint,Glacial,City,Airport,Harbour,Tributary};
struct Path {
    unsigned kind{};
    double value{};
    std::vector<std::vector<Point>> rings;
};
using Paint=std::function<void(const Path&)>;
void Paths(Tile tile,double margin,const Paint& draw);
} // namespace geography
