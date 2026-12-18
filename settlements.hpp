#pragma once
#include "terrain.hpp"
namespace geography {
class Settlements {
    struct Site {
        Geography centre;
        unsigned kind{};
        U32 key{};
        double radius{},strength{},sin{},cos{};
    };
    Tile key_;
    std::vector<Site> sites_;
    Site Anchor(Geography p,unsigned kind,double value) const;
public:
    explicit Settlements(Tile key):key_(key) {}
    void Add(const Path& path);
    bool Define(Geography p,const Sample& base,const Elevations& field,Ground& ground,double spacing) const;
    std::size_t BytesUsed() const {return sites_.capacity()*sizeof(Site);}
};
} // namespace geography
