#include "settlements.hpp"

namespace geography {
Settlements::Site Settlements::Anchor(Geography p,unsigned kind,double value) const {
    Site site{};
    site.centre=p;site.kind=kind;
    site.key=Hash(U32(std::round(p.u*360.*131072)),U32(std::round(p.v*180.*131072)),U32(kind)+74071);
    const auto angle=(Unit(Hash(site.key,5,22))-.5)*1.45;
    site.sin=std::sin(angle);site.cos=std::cos(angle);
    if (kind==City) {
        site.radius=std::clamp(std::sqrt(value/(2250*pi))*1180.,820.,46000.);
        site.strength=Rise(7.,16.5,std::log(std::max(1.,value)));
    } else {
        site.radius=kind==Airport?880.+value*420.:620.;
        site.strength=value;
    }
    return site;
}
void Settlements::Add(const Path& path) {
    auto point=path.rings.front().front();
    sites_.push_back(Anchor(World(key_,point.x,point.y),path.kind,path.value));
}

bool Settlements::Define(Geography p,const Sample& sample,const Elevations& field,Ground& g,double spacing) const {
    const bool footprint=g.use==Residential;
    const bool wet=g.use==Sea || g.use==Lake || g.use==River;
    const auto light=sample.colour.light;
    const Site* chosen=nullptr;
    double best=0.,population=0.,east=0.,south=0.;
    auto set=[&](unsigned use) {
        g.use=use;g.source=SettlementFit;
        return true;
    };
    unsigned visited=0;
    for (const auto& site:sites_) {
        if (++visited%64==0) Checkpoint();
        if (std::abs(p.v-site.centre.v)*circumference*.5>site.radius) continue;
        const auto [x,z]=Local(site.centre,p);
        const auto d2=x*x+z*z;
        if (d2>site.radius*site.radius) continue;
        if (site.kind!=City) {
            const double a=x*site.cos+z*site.sin,b=z*site.cos-x*site.sin;
            if (site.kind==Airport && !wet && sample.slope<.17 && spacing<190.) {
                if (std::abs(b)<24.) {
                    g.finish=std::abs(b)<1.9 && std::fmod(std::abs(a),42.)<20.?2u:std::abs(b)>21.?4u:0u;
                    return set(Runway);
                }
                if (std::abs(b)<115. && std::abs(a)<site.radius*.78) return set(Industrial);
                if (b>=115. && b<185. && std::abs(a)<site.radius*.24) {
                    g.height=14;g.finish=2;g.slope=0.;return set(Warehouse);
                }
            }
            if (site.kind==Harbour && g.shore<210. && spacing<95.) {
                if (g.use==Sea && g.shore<86. && std::abs(std::remainder(a,98.))<8.) {
                    g.metres=2.;return set(Quay);
                }
                if (!wet && sample.slope<.2) return set(Port);
            }
            continue;
        }
        const double radius=std::sqrt(d2)/site.radius;
        const auto score=(1.-Rise(.02,1.,radius))*(.46+.54*site.strength);
        if (score>best) {
            best=score;chosen=&site;
            population=site.strength;east=x;south=z;
        }
    }
    if (wet || g.use==Ice || sample.slope>.64) return false;
    const auto fringe=Rise(.13,.52,light);
    const bool settled=footprint || (best>.24 && (sample.slope<.24 || best>.73)) ||
                       (light>.55 && sample.slope<.12 && sample.roughness>-.38);
    if (!settled) return false;
    double density=std::clamp(.15+.53*best+.32*fringe+.12*population-.28*sample.slope,.1,1.);
    if (spacing>76.) return set(density>.73?Commercial:Residential);

    // Every street plan is expressed in metres relative to a settlement
    // centre. A lit or mapped urban extent without a point uses a globally
    // aligned district grid. No address depends on a render chunk's origin.
    Site district{};
    if (!chosen) {
        const auto rows=512.;
        const auto v=(std::min(rows-1.,std::floor(p.v*rows))+.5)/rows;
        const auto columns=std::max(1.,std::round(2*rows*std::sin(v*pi)));
        const auto u=(std::floor(p.u*columns)+.5)/columns;
        district=Anchor({u,v},City,18000.);
        chosen=&district;
        const auto offset=Local(chosen->centre,p);
        east=offset.x;south=offset.y;
    }
    const auto& city=*chosen;
    const auto a=east*city.cos+south*city.sin;
    const auto b=south*city.cos-east*city.sin;
    const double bend=13.+26.*Unit(Hash(city.key,204,1));
    const double x=a+bend*std::sin(b*.0021)+7.*std::sin(b*.0063);
    const double z=b+bend*.69*std::sin(a*.0015);
    const double w=103.+48.*Unit(Hash(city.key,6,0));
    const double h=83.+51.*Unit(Hash(city.key,5,0));
    const int i=int(std::floor(x/w)),j=int(std::floor(z/h));
    const double u=x-i*w,v=z-j*h;
    const auto column=U32(i),row=U32(j);
    const U32 block=Hash(column,row,city.key);
    const double dx=std::min(u,w-u),dz=std::min(v,h-v);
    const bool along=dz<=dx;
    const auto main=along?(j+(v>h*.5))%5==0:(i+(u>w*.5))%6==0;
    const auto road=main?9.:4.;
    const auto edge=std::min(dx,dz);
    if (edge<road) {
        g.finish=(along?1u:0u)|(edge<1.?2u:0u)|(edge>road-1.4?4u:0u);
        return set(main?Arterial:Asphalt);
    }
    if (edge<9.5) return set(Residential);
    if (block%23==1 || sample.slope>.36) return set(Park);
    if (block%41==2) return set(Sport);
    const bool industrial=block%11==0 && best<.62;
    const int nx=industrial?2:3+int(block&1),nz=industrial?2:3;
    const double sx=(w-19.)/nx,sz=(h-19.)/nz;
    const int tx=int((u-9.5)/sx),tz=int((v-9.5)/sz);
    const auto parcel=Hash(U32(tx),U32(tz),block);
    if (tx>0 && tx<nx-1 && tz==1 && block%4) return set(Park);
    const double cx=9.5+(tx+.5)*sx,cz=9.5+(tz+.5)*sz;
    const double qx=std::abs(u-cx)/sx,qz=std::abs(v-cz)/sz;
    const auto parcelDensity=.21+.235*Unit(Hash(parcel,2,5));
    const double coverage=std::min(.455,parcelDensity+.068*density);
    if (qx>=coverage || qz>=coverage || Unit(Hash(parcel,34,82))>density+.4)
        return set(industrial?Industrial:(density>.65?Commercial:Residential));
    // Invert the low-frequency street bends at the lot centroid. All columns
    // in a footprint use one foundation, including lots split by a grid edge.
    double ca=x-u+cx,cb=z-v+cz;
    for (int iter=0;iter<4;iter++) {
        ca=x-u+cx-bend*std::sin(cb*.0021)-7.*std::sin(cb*.0063);
        cb=z-v+cz-bend*.69*std::sin(ca*.0015);
    }
    const auto centreEast=ca*city.cos-cb*city.sin,centreSouth=ca*city.sin+cb*city.cos;
    const auto [du,dv]=Destination(city.centre,centreEast,centreSouth);
    const auto count=double(1<<key_.z);
    const double fx=std::remainder(du*count-key_.x,count);
    const double fz=dv*count*.5-key_.y;
    g.metres=field.HeightAt(fx,fz);
    if (g.nearSea || (g.metres<0. && sample.datum>0.)) g.metres=std::max(2.,g.metres);
    const auto focus=1.-Rise(.02,1.,std::hypot(centreEast,centreSouth)/city.radius);
    const double core=std::max(0.,focus*city.strength);
    const double varied=Unit(Hash(parcel,53,2));
    const double podium=1.+std::round((1.5+5.*population)*varied);
    const double high=std::pow(core,2.)*std::pow(varied,2.5)*(block%7?28.:63.);
    const auto floors=std::clamp(std::round(podium+high),1.,80.);
    g.height=industrial?9u+block%6:unsigned(std::round(floors*3.22+1.2));
    g.slope=0.;g.finish=(parcel>>8)&15;
    return set(industrial?Warehouse:floors>9?Tower:Building);
}
} // namespace geography
