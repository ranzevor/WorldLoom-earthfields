#include "settlements.hpp"
#include "lattice.hpp"

namespace geography {
namespace {
constexpr int halo=10;
constexpr double infinity=1.e20;
bool Wet(unsigned use) {return use==Sea || use==Lake || use==River;}
bool Transit(unsigned use) {return use==Asphalt || use==Rail || use==Arterial || use==Deck;}
Window<Tile,Patch<Byte>>& LocalWater() {
    static Window<Tile,Patch<Byte>> data(3u<<20);
    return data;
}
Window<Tile,Patch<Byte>>& ShoreWater() {
    static Window<Tile,Patch<Byte>> data(3u<<20);
    return data;
}
Byte MaskAt(Geography p) {return Byte(WaterMask(p.u,p.v));}
struct Pixel {
    float distance{512.f};
    Byte use{},base{},finish{},marine{},priority{},source{};
    bool Water() const {return Wet(base);}
};

void Habitat(Ground& g,const Sample& terrain,const Elevations& field,double x,double y) {
    const auto s=terrain.colour;
    const auto green=(s.green-s.red)/(.08+s.green+s.red);
    const double wet=field.AnnualRain(x,y),warm=field.AnnualTemperature(x,y)-.0045*std::max(0.,g.metres-600.);
    const double brightness=(s.red+s.green+s.blue)/3.;
    const auto dry=std::max(0.,s.red-s.green);
    const auto rough=terrain.roughness;
    if (g.nearSea && g.shore<10. && g.metres<3.7 && g.slope<.13 && green<.085) {
        g.use=Beach;g.source=CoastalFit;
    } else if (g.slope>.83 || (g.slope>.48 && green<.055)) {
        g.use=Rock;
    } else if (warm<0. && brightness>.69 && std::abs(s.red-s.blue)<.16) {
        g.use=Ice;
    } else if (g.slope<.045 && wet>2.7 && g.coastal && g.shore<95. && green>.075) {
        g.use=Wetland;
    } else if (wet>.64 && warm>2.5 && g.slope<.13 && s.light>.035 &&
               green>-.075 && green<.195 && s.red>s.blue && rough>-.52) {
        g.use=green>.1 && rough>.39 ? Orchard : Cropland;
    } else if (green>.135 || (green>.065 && wet>1.25 && brightness<.32) ||
               (green>.029 && wet>3. && warm>12. && s.green>s.blue)) {
        g.use=Forest;
    } else if (brightness>.44 && dry>.045 && wet<1.3) {
        g.use=Bare;
    } else if (warm>1. && wet>.35 && green>-.044 && brightness>.08 && s.green>s.blue) {
        g.use=wet>1. || rough<0.?Grass:Scrub;
    }
}
} // namespace

class Model {
    Tile key_;
    Elevations terrain_;
    Settlements towns_;
    int side_{},pitch_{};
    double metre_{};
    std::vector<double> pitchEast_;
    std::vector<Pixel> map_;
    Pixel& Cell(int x,int y) {return map_[(y+halo)*pitch_+x+halo];}
    const Pixel& Cell(int x,int y) const {return map_[(y+halo)*pitch_+x+halo];}

    void Water() {
        ReadLattice(LocalWater(),key_,side_,halo,false,.5,MaskAt,
            [&](int i,int j,std::span<const Byte> row) {
                auto* dest=map_.data()+j*pitch_+i;
                for (const auto mask:row) {
                    dest->use=dest->base=mask;
                    dest->source=Byte(mask==Wild?ReliefFit:WaterFit);
                    ++dest;
                }
            });
    }
    void Rasterize(const Path& path) {
        Checkpoint();
        if (path.kind==City || path.kind==Airport || path.kind==Harbour) {towns_.Add(path);return;}
        const int first=-halo,last=side_+halo-1;
        const auto kind=path.kind;
        const bool polygon=kind==Footprint || kind==Glacial;
        const bool channel=kind==Drain || kind==Canal || kind==Tributary;
        const int priority=kind==Highway?10:kind==Tracks?9:kind==Road?8:channel?6:kind==Glacial?4:2;
        const unsigned surface=kind==Highway?Arterial:kind==Tracks?Rail:kind==Road?Asphalt:
                               channel?River:kind==Glacial?Ice:Residential;
        auto colour=[&](int i,int j,unsigned finish) {
            auto& p=Cell(i,j);
            if (polygon) {
                if (!p.priority && p.base==Wild) {
                    p.use=Byte(surface);p.priority=Byte(priority);
                    p.source=Byte(kind==Glacial?VegetationFit:SettlementFit);
                }
                return;
            }
            if (channel) {
                if (p.base!=Wild || (kind==Tributary && p.use==Residential)) return;
                p.base=River;
                if (Transit(p.use)) {p.use=Deck;return;}
                p.use=River;p.priority=Byte(priority);
                p.source=Byte(kind==Tributary?ChannelFit:WaterFit);
                return;
            }
            if (priority<p.priority) return;
            p.use=Byte(p.Water()?Deck:surface);
            p.priority=Byte(priority);p.finish=Byte(finish);p.source=RouteSurvey;
        };
        if (polygon) {
            std::vector<std::pair<int,double>> hits;
            hits.reserve(128);
            for (const auto& ring:path.rings) {
                if (ring.size()<3) continue;
                auto a=ring.back();
                std::size_t count=0;
                for (const auto b:ring) {
                    if (!(count++%256)) Checkpoint();
                    if (a.y!=b.y) {
                        const auto minY=std::max(first,int(std::ceil(std::min(a.y,b.y)*side_-.5)));
                        const auto maxY=std::min(last,int(std::ceil(std::max(a.y,b.y)*side_-.5))-1);
                        for (int j=minY;j<=maxY;j++) {
                            const auto t=((j+.5)/side_-a.y)/(b.y-a.y);
                            hits.emplace_back(j,std::lerp(a.x,b.x,t)*side_);
                        }
                    }
                    a=b;
                }
            }
            std::sort(hits.begin(),hits.end());
            for (std::size_t k=0;k+1<hits.size();) {
                const auto [j,x]=hits[k++];
                if (j!=hits[k].first) continue;
                const auto start=std::max(first,int(std::ceil(x-.5)));
                const auto end=std::min(last,int(std::ceil(hits[k++].second-.5))-1);
                for (int i=start;i<=end;i++) colour(i,j,0);
            }
        } else if (path.value>0) {
            const auto radius=std::max(.5*path.value,.56*metre_);
            const double ry=radius/metre_;
            for (const auto& line:path.rings) for (std::size_t k=1;k<line.size();++k) {
                if (!(k%128)) Checkpoint();
                const double x0=line[k-1].x*side_,x1=line[k].x*side_;
                const double y0=line[k-1].y*side_,y1=line[k].y*side_;
                const double dy=(y1-y0)*metre_;
                const int minY=std::max(first,int(std::floor(std::min(y0,y1)-ry)));
                const int maxY=std::min(last,int(std::ceil(std::max(y0,y1)+ry)));
                for (int j=minY;j<=maxY;j++) {
                    const double across=pitchEast_[j+halo],rx=radius/across;
                    const double dx=(x1-x0)*across,d2=dx*dx+dy*dy;
                    if (d2<1.e-12) continue;
                    const double lineWidth=radius*std::sqrt(d2);
                    const bool east=std::abs(dx)>=std::abs(dy);
                    const double py=(j+.5-y0)*metre_;
                    double minX=std::min(x0,x1)-rx,maxX=std::max(x0,x1)+rx;
                    if (std::abs(dy)>1.e-5) {
                        const auto x=x0+(dx*py/dy)/across,delta=lineWidth/(std::abs(dy)*across)+1.;
                        minX=std::max(minX,x-delta);maxX=std::min(maxX,x+delta);
                    }
                    const int begin=int(std::clamp(std::floor(minX),double(first),double(last+1)));
                    const int end=int(std::clamp(std::ceil(maxX),double(first-1),double(last)));
                    for (int i=begin;i<=end;i++) {
                        const double px=(i+.5-x0)*across;
                        const double t=std::clamp((px*dx+py*dy)/d2,0.,1.);
                        const double a=px-t*dx,b=py-t*dy,gap=a*a+b*b;
                        if (gap>radius*radius) continue;
                        const unsigned marking=(east?1u:0u)|(gap<.24*across*metre_?2u:0u)|
                                               (gap>radius*radius*.63?4u:0u);
                        colour(i,j,marking);
                    }
                }
            }
        }
    }


    struct Coast {
        float metres=1024.f;
        Byte kind=0;
        bool sea=false;
    };
    static constexpr int border=27;
    int wide{},side{};
    std::vector<Coast> coast_;
    void BroadShore() {
        coast_.resize(side*side);
        const double metres=metre_*side_/wide;
        ReadLattice(ShoreWater(),key_,wide,border,false,.5,MaskAt,
            [&](int i,int j,std::span<const Byte> row) {
                auto* dest=coast_.data()+j*side+i;
                for (const auto mask:row) {
                    dest->kind=mask;
                    dest->sea=mask==Sea;
                    ++dest;
                }
            });
        const auto relax=[](Coast& p,const Coast& q,double d) {
            const bool jump=(p.kind==Wild)!=(q.kind==Wild);
            const auto v=jump?d*.5:d+q.metres;
            if (v>=p.metres) return;
            p.metres=static_cast<float>(v);
            if (p.kind==Wild) p.sea=q.sea;
        };
        for (int dir:{1,-1}) for (int j=1;j<side-1;j++) {
            Checkpoint();
            const int row=dir>0?j:side-1-j;
            const double ax=Parallel(key_,row-border+.5,wide),diagonal=std::hypot(ax,metres);
            for (int i=1;i<side-1;i++) {
                const int k=j*side+i;
                auto& p=coast_[dir>0?k:side*side-1-k];
                relax(p,*(&p-dir),ax);relax(p,*(&p-dir*side),metres);
                relax(p,*(&p-dir*(side-1)),diagonal);relax(p,*(&p-dir*(side+1)),diagonal);
            }
        }
    }
    std::pair<double,bool> Distance(double x,double y,const Pixel& p) const {
        const double ax=x*wide-.5,ay=y*wide-.5;
        const int i=int(std::floor(ax)),j=int(std::floor(ay));
        double sum=0,weight=0;
        bool sea=p.marine!=0;
        const double local=p.distance;
        if (local<=metre_*2. || p.base==River) return {local,sea};
        for (int r=0;r<2;r++) for (int c=0;c<2;c++) {
            const auto& q=coast_[(j+border+r)*side+i+border+c];
            if ((q.kind==Wild)!=(!p.Water())) continue;
            const double w=(c?ax-i:1.-(ax-i))*(r?ay-j:1.-(ay-j));
            sum+=w*q.metres;weight+=w;
            if (q.sea && q.metres<256.f) sea=true;
        }
        if (weight==0.) return {local,sea};
        const double coarse=std::max(metre_,sum/weight);
        const double edge=std::min({x,y,1.-x,1.-y})*side_;
        const double unreliable=1.-Rise(edge+halo-4.,edge+halo+3.,local/metre_);
        const double blend=Rise(2.,6.,local/metre_)*(1.-unreliable*Rise(0.,24.,edge));
        return {std::lerp(local,std::min(local,coarse),blend),sea};
    }
    const Pixel& Representative(double x,double y,double span) const {
        const auto& centre=Cell(int(x*side_),int(y*side_));
        const double width=std::min(span*side_*(1<<key_.z),double(halo*2));
        if (width<=1.01) return centre;
        const int n=std::clamp(int(std::ceil(width)),2,7);
        int water=0,roads=0,channels=0,structures=0;
        const Pixel *land=nullptr,*lake=nullptr,*bridge=nullptr,*road=nullptr,*stream=nullptr,*town=nullptr;
        double dl=infinity,dw=infinity,dr=infinity;
        for (int j=0;j<n;j++) for (int i=0;i<n;i++) {
            const double u=(i+.5)/n-.5,v=(j+.5)/n-.5;
            const auto& p=Cell(int(std::floor(x*side_+width*u)),int(std::floor(y*side_+width*v)));
            const double d=u*u+v*v;
            if (p.use==Deck) bridge=&p;
            if (p.Water()) {
                ++water;
                if (p.base==River) {++channels;stream=&p;}
                if (d<dw) {dw=d;lake=&p;}
            } else if (p.use==Residential) {++structures;town=&p;}
            else if (d<dl) {dl=d;land=&p;}
            if (Transit(p.use)) {
                ++roads;
                const double score=d-p.priority*.06;
                if (score<dr) {dr=score;road=&p;}
            }
        }
        const int count=n*n;
        if (bridge && roads*6>=count) return *bridge;
        if (lake && (water*2>count || (water*2==count && centre.Water()))) return *lake;
        if (stream && channels*6>=count) return *stream;
        if (road && roads*(road->use==Arterial?8:5)>=count) return *road;
        if (town && structures*2>=count) return *town;
        if (land && centre.Water()) return *land;
        return centre;
    }

    void Shores() {
        for (int y=1-halo;y<side_+halo-1;y++) for (int x=1-halo;x<side_+halo-1;x++) {
            if (x==1-halo) Checkpoint();
            auto& p=Cell(x,y);
            p.marine=Byte(p.base==Sea);
            for (int k:{-1,1,-pitch_,pitch_}) {
                const auto& q=*(&p+k);
                if (q.Water()==p.Water()) continue;
                const double raw=std::abs(k)==1?pitchEast_[y+halo]:metre_;
                p.distance=std::min(p.distance,static_cast<float>(raw*.5));
                if (q.base==Sea) p.marine=1;
            }
        }
        const auto relax=[](Pixel& p,const Pixel& q,double d) {
            if (p.Water()!=q.Water() || p.distance<=q.distance+d) return;
            p.distance=static_cast<float>(q.distance+d);
            if (!p.Water()) p.marine=q.marine;
        };
        for (int sign:{1,-1}) for (int y=1;y<pitch_-1;y++) {
            Checkpoint();
            const double dx=pitchEast_[sign>0?y:pitch_-1-y],diag=std::hypot(dx,metre_);
            for (int x=1;x<pitch_-1;x++) {
                const int k=y*pitch_+x;
                auto& p=map_[sign>0?std::size_t(k):map_.size()-1-std::size_t(k)];
                relax(p,*(&p-sign),dx);relax(p,*(&p-sign*pitch_),metre_);
                relax(p,*(&p-sign*(pitch_+1)),diag);relax(p,*(&p-sign*(pitch_-1)),diag);
            }
        }
    }
public:
    explicit Model(Tile key):key_(key),terrain_(key),towns_(key) {
        side_=256;
        wide=128>>Subdivision(key);
        side=wide+2*border;
        pitch_=side_+2*halo;
        const auto n=1<<key.z;
        metre_=circumference/(n*side_);
        pitchEast_.resize(pitch_);
        for (int i=0;i<pitch_;i++) pitchEast_[i]=Parallel(key_,i-halo+.5,side_);
        map_.resize(std::size_t(pitch_)*pitch_);
        Water();
        Paths(key,double(halo)/side_,[&](const Path& p){Rasterize(p);});
        if (std::any_of(map_.begin(),map_.end(),[](const Pixel& p){return p.base==Wild;}))
            terrain_.Tributaries([&](const Path& p){Rasterize(p);});
        Shores();
        BroadShore();
    }
    std::size_t BytesUsed() const {
        return sizeof(*this)+pitchEast_.capacity()*sizeof(double)+map_.capacity()*sizeof(Pixel)+coast_.capacity()*sizeof(Coast)+
               towns_.BytesUsed()+terrain_.BytesUsed();
    }
    Ground At(double x,double y,double span) const {
        const auto position=World(key_,x,y);
        const auto& pixel=Representative(x,y,span);
        const auto field=terrain_.At(x,y);
        const auto [distance,marine]=Distance(x,y,pixel);
        auto h=field.height;
        const auto base=pixel.base;
        unsigned source=pixel.source;
        if (base==Sea) {
            const double toe=1.15+distance*std::clamp(.052+.43*field.slope,.052,.38);
            const double shelf=std::max(toe,-field.height);
            h=-std::max(.9,std::lerp(toe,shelf,Rise(10.,460.,distance)));
        } else if (base==Lake) {
            const auto index=static_cast<int>(&pixel-map_.data());
            const auto lake=World(key_,(index%pitch_-halo+.5)/side_,(index/pitch_-halo+.5)/side_);
            h=LakeStage(lake.u,lake.v);
        } else if (base==River) {
            const double cut=std::clamp(distance*.05+field.slope*3.,.3,2.5);
            h=std::max(0.,field.height-cut);
        } else if (marine) {
            const double grade=std::clamp(.045+.93*field.slope,.045,.91);
            if (h<0.) h=.7+grade*std::min(95.,distance);
            else if (field.slope<.2 && !Transit(pixel.use) && pixel.use!=Residential)
                h=std::lerp(std::min(h,.85+distance*grade),h,Rise(5.,70.,distance));
            h=std::max(0.,h);
            if (pixel.use==Wild && distance<30.) source=CoastalFit;
        } else if (h<0. && (field.datum< -480. || field.datum>=0.)) {
            h=std::max(0.,field.roughness*2.+field.slope*10.);
        }
        Ground ground{h,field.slope,distance,pixel.use,pixel.use==Deck?unsigned(base):0u,
                      pixel.finish,source,marine,distance<252.};
        const double spacing=circumference*span;
        if (Transit(pixel.use) || pixel.use==Ice) return ground;
        if (pixel.use!=River && pixel.use!=Lake && spacing<760. &&
            towns_.Define(position,field,terrain_,ground,spacing)) return ground;
        if (pixel.use==Wild) Habitat(ground,field,terrain_,x,y);
        return ground;
    }
};

namespace {
Window<Tile,Model>& Surfaces() {
    static Window<Tile,Model> data(64u<<20);
    return data;
}
}
void ReduceSurface(unsigned percent) {
    Surfaces().Reduce(percent);
    LocalWater().Reduce(percent);
    ShoreWater().Reduce(percent);
}
std::shared_ptr<const Model> ModelFor(Tile tile) {
    return Surfaces().Get(tile,[&]{
        Survey sample;
        return std::make_shared<Model>(tile);
    });
}
Ground Fit(double u,double v,double span) {
    u-=std::floor(u);
    const double metres=span*circumference;
    if (metres>=7200.) return Planet(u,v,true);
    const int zoom=metres<28.?16:metres<108.?13:metres<430.?10:metres<1720.?8:6;
    const auto n=double(1<<zoom);
    const double x=std::clamp(u*n,0.,n-1.e-9);
    const double y=std::clamp(v*n*.5,0.,n*.5-1.e-9);
    const Tile tile{zoom,int(x),int(y)};
    return ModelFor(tile)->At(x-tile.x,y-tile.y,span);
}
} // namespace geography
