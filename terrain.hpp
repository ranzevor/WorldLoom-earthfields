#pragma once
#include "paths.hpp"
namespace geography {
struct Sample {
    double height{},slope{},datum{},relief{},roughness{};
    Spectrum colour{};
};
// Subdivide work units while retaining the same physical sample lattice,
// climate reference cell and metric for all of a cell's children.
constexpr int Subdivision(Tile key) {return key.z==16?2:key.z==13?1:0;}
constexpr Tile Reference(Tile key) {
    const auto n=Subdivision(key);
    return {key.z-n,key.x>>n,key.y>>n};
}
struct Geography {
    double u,v;
};
inline Geography Canonical(double u,double v) {
    v-=2.*std::floor(v*.5);
    if (v>1.) {v=2.-v;u+=.5;}
    return {u-std::floor(u),v};
}
inline double EastScale(double v,double pitch) {
    // At the exact pole use the centre of the first resolvable row.
    const double half=pitch/circumference;
    return std::sin(pi*std::clamp(v,half,1.-half));
}
inline double Parallel(Tile key,double row,int n) {
    const double pitch=circumference/((1<<key.z)*double(n));
    const double v=Canonical(0.,(key.y+row/n)*2./(1<<key.z)).v;
    return pitch*EastScale(v,pitch);
}

// Azimuthal equidistant coordinates and their inverse have no longitude
// division. A district keeps its metre scale when it spans a pole or seam.
inline Point Local(Geography centre,Geography p) {
    const double a=centre.v*pi,b=p.v*pi,d=std::remainder(p.u-centre.u,1.)*2.*pi;
    const double sa=std::sin(a),ca=std::cos(a),sb=std::sin(b),cb=std::cos(b);
    const double e=sb*std::sin(d),s=ca*sb*std::cos(d)-sa*cb;
    const double chord=std::hypot(e,s);
    const double arc=std::atan2(chord,ca*cb+sa*sb*std::cos(d));
    const double distance=arc*circumference/(2*pi);
    if (chord<1.e-15) return {0.,distance};
    return {e*distance/chord,s*distance/chord};
}
inline Geography Destination(Geography centre,double east,double south) {
    const auto d=std::hypot(east,south);
    if (d==0.) return centre;
    const double a=centre.v*pi,arc=d*2.*pi/circumference;
    const double f=std::cos(arc),g=std::sin(arc)/d;
    const double lat=std::cos(a)*f-std::sin(a)*south*g;
    const double x=std::sin(a)*f+std::cos(a)*south*g,y=east*g;
    return Canonical(centre.u+std::atan2(y,x)/(2.*pi),std::atan2(std::hypot(x,y),lat)/pi);
}
inline double MixEase(double x) {return x*x*(3.-2.*x);}
inline double Rise(double lo,double hi,double x) {return MixEase(std::clamp((x-lo)/(hi-lo),0.,1.));}
inline U32 Hash(U32 a,U32 b,U32 c) {
    U32 x=(a*0x8da6b343u)^(b*0xd8163841u)^(c*0xcb1ab31fu);
    x=(x^(x>>16))*0x7feb352du;
    x=(x^(x>>15))*0x846ca68bu;
    return x^(x>>16);
}
inline double Unit(U32 x) {return (x>>8)*(1./16777216.);}
inline Geography World(Tile key,double x,double y) {
    const auto count=double(1<<key.z);
    return Canonical((key.x+x)/count,(key.y+y)*2./count);
}
class Elevations {
    struct Field;
    std::unique_ptr<Field> field_;
public:
    explicit Elevations(Tile key);
    ~Elevations();
    Sample At(double x,double y) const;
    double HeightAt(double x,double y) const;
    double AnnualRain(double x,double y) const;
    double AnnualTemperature(double x,double y) const;
    void Tributaries(const Paint& paint) const;
    std::size_t BytesUsed() const;
};
} // namespace geography
