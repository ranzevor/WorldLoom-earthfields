#include "lattice.hpp"
#include <queue>
#include <functional>

namespace geography {
namespace {
struct Vector {double x,y,z;};
Vector Sphere(Geography p) {
    const double az=p.u*2*pi,el=(.5-p.v)*pi;
    const double radius=circumference/(2*pi),parallel=std::cos(el)*radius;
    return {parallel*std::cos(az),radius*std::sin(el),parallel*std::sin(az)};
}

double Noise(const Vector& p,double scale,U32 seed) {
    const auto x=p.x/scale,y=p.y/scale,z=p.z/scale;
    const int i=int(std::floor(x)),j=int(std::floor(y)),k=int(std::floor(z));
    const auto curve=[](double a){return a*a*a*(a*(a*6-15)+10);};
    const auto a=curve(x-i),b=curve(y-j),c=curve(z-k);
    const auto line=[&](int r,int s) {
        return std::lerp(Unit(Hash(U32(i),U32(r),U32(s)^seed)),
                         Unit(Hash(U32(i+1),U32(r),U32(s)^seed)),a);
    };
    return 2*std::lerp(std::lerp(line(j,k),line(j+1,k),b),
                       std::lerp(line(j,k+1),line(j+1,k+1),b),c)-1;
}

double Curve(double a,double b,double c,double d,double t) {
    const auto tangent=[](double m,double n){return m*n>0?2.*m*n/(m+n):0.;};
    const double l=tangent(b-a,c-b),r=tangent(c-b,d-c);
    return b+t*(l+t*(3.*(c-b)-2*l-r+t*(2.*(b-c)+l+r)));
}
struct Node {
    float high{},base{},range{},rough{};
};
struct Axis {
    double value{},low{},high{};
};
Axis Support(Geography p) {
    const double x=p.u*21600.-.5,y=p.v*10800.-.5;
    const int i=int(std::floor(x)),j=int(std::floor(y));
    double rows[4]{};
    double lo=1.e8,hi=-1.e8;
    for (int k=0;k<4;k++) {
        double z[4]{};
        const double v=(j+k-.5)/10800.;
        for (int a=0;a<4;a++) {
            z[a]=Height((i+a-.5)/21600.,v);
            if (k>0 && k<3 && a>0 && a<3) {
                lo=std::min(lo,z[a]);hi=std::max(hi,z[a]);
            }
        }
        rows[k]=Curve(z[0],z[1],z[2],z[3],x-i);
    }
    return {Curve(rows[0],rows[1],rows[2],rows[3],y-j),lo,hi};
}
Node Form(Geography p,double spacing) {
    const auto axis=Support(p);
    const auto h=axis.value;
    const auto sx=1./21600.,sy=1./10800.;
    const auto west=Height(p.u-sx,p.v),east=Height(p.u+sx,p.v);
    const auto north=Height(p.u,p.v-sy),south=Height(p.u,p.v+sy);
    const auto hx=std::abs(east-west),hy=std::abs(north-south);
    const double relief=std::min(2700.,std::max(axis.high-axis.low,std::hypot(hx,hy)*.54));
    const auto bend=std::min(650.,std::abs((east+west+north+south)*.25-h));
    // Sub-grid displacement vanishes at survey knots, then follows local
    // relief. Nearly flat fields stay flat, even at very close range.
    const auto dx=std::sin(pi*(p.u*21600.-.5)),dy=std::sin(pi*(p.v*10800.-.5));
    const auto influence=std::min(1.,std::sqrt(dx*dx+dy*dy));
    const auto a=Sphere(p);
    const double region=Noise(a,1500.,0x97a1);
    double detail=0.,energy=0.,scale=970.,weight=1.;
    for (unsigned octave=0;octave<6 && scale>=spacing*.8;octave++) {
        const double wave=Noise(a,scale,0x428b+octave*683);
        const double ridge=.45-std::abs(wave+region*.09);
        const double grain=std::lerp(wave,ridge,Rise(80.,600.,relief)*.74);
        detail+=weight*grain;
        energy+=weight;
        weight*=.52;scale*=.48;
    }
    const double amplitude=(1.15+relief*.165+bend*.11)*influence;
    const double y=h+(energy>0 ? detail*amplitude : 0.);
    return {float(y),float(h),float(relief),float(region)};
}
struct ClimateCell {
    std::array<double,4> rain{},temperature{};
    explicit ClimateCell(Tile key) {
        for (int k=0;k<4;k++) {
            Checkpoint();
            const auto p=World(key,k%2,k/2);
            temperature[k]=Climate(p.u,p.v,1);
            rain[k]=Climate(p.u,p.v,2);
        }
    }
    std::size_t BytesUsed() const {return sizeof(*this);}
};
Window<Tile,ClimateCell>& ClimateCells() {
    static Window<Tile,ClimateCell> store(1u<<20);
    return store;
}
Window<Tile,Patch<Node>>& HeightNodes() {
    static Window<Tile,Patch<Node>> store(12u<<20);
    return store;
}
// A global drainage graph feeds two refinements. Each child has a single
// deterministic outlet into its parent's downstream neighbour. All children
// sharing that edge use the very same pair of cell centres.
constexpr int globeLevel=10,channelLevel=18,branchBits=4,branch=1<<branchBits;
struct Drain {
    float flow{};
    std::int8_t dx{},dy{};
    bool Moves() const {return dx || dy;}
};
struct Network {
    std::vector<Drain> links;
    std::size_t BytesUsed() const {return sizeof(*this)+links.capacity()*sizeof(Drain);}
};
Window<Tile,Network>& Networks() {
    static Window<Tile,Network> cache(12u<<20);
    return cache;
}
Window<int,Network>& Watersheds() {
    static Window<int,Network> cache(16u<<20);
    return cache;
}

struct Vertex {
    float height{};
    float amount{};
    int next=-1;
    int rank=-1;
    bool seen{},terminal{};
    std::int8_t dx{},dy{};
    void Direct(int target,int x,int y) {
        next=target;dx=static_cast<std::int8_t>(x);dy=static_cast<std::int8_t>(y);
    }
};
struct Graph {
    int level,n,width,height,x0,y0;
    bool global;
    std::vector<Vertex> points;
    explicit Graph(Tile tile):level(tile.z),n(1<<tile.z),
        width(level==globeLevel?n:branch),height(level==globeLevel?n/2:branch),
        x0(tile.x*branch),y0(tile.y*branch),global(level==globeLevel),
        points(std::size_t(width)*height) {}
    Geography Centre(int x,int y) const {return {(x0+x+.5)/n,2.*(y0+y+.5)/n};}
    int Index(int x,int y) const {
        if (global) Mirror(x,y,n);
        else if (x<0 || x>=width || y<0 || y>=height) return -1;
        return y*width+x;
    }
    void Read() {
        const double pitch=circumference/n;
        const int ratio=1<<(channelLevel-level);
        const auto climate=global?nullptr:ClimateCells().Get(Tile{level-branchBits,x0/branch,y0/branch},[&]{
            return std::make_shared<ClimateCell>(Tile{level-branchBits,x0/branch,y0/branch});
        });
        // Climate is integrated at the cell centre. Rainfall is measured in
        // units of the equatorial fine cell area, including latitude.
        for (int y=0;y<height;y++) {
            Checkpoint();
            const auto latitude=Centre(0,y).v;
            const double area=ratio*ratio*EastScale(latitude,pitch);
            double rain=0.;
            for (int x=0;x<width;x++) {
                const auto p=Centre(x,y);
                auto& cell=points[y*width+x];
                const auto cover=WaterMask(p.u,p.v);
                cell.terminal=cover!=Wild;
                if (cell.terminal) {
                    cell.height=cover==Sea?0.f:float(Height(p.u,p.v,global));
                    continue;
                }
                double rough=0.;
                if (level==channelLevel) {
                    const auto node=Form(p,pitch*.45);
                    cell.height=node.high;
                    rough=node.rough;
                } else cell.height=float(Height(p.u,p.v,global));
                if (global) {
                    if (!x || x%4==0 || rain==0.) rain=Climate((x/4*4+2.)/n,p.v,2);
                } else {
                    const auto& value=climate->rain;
                    const double u=(x+.5)/width,v=(y+.5)/height;
                    rain=std::lerp(std::lerp(value[0],value[1],u),std::lerp(value[2],value[3],u),v);
                }
                cell.amount=float(area*std::clamp(rain*.38+rough*.07,.12,1.85));
            }
        }
    }
    std::shared_ptr<Network> Accumulate() {
        // Priority flood supplies an acyclic direction on flats and in
        // depressions. Steepest physical fall wins on unfilled terrain.
        using Entry=std::pair<float,int>;
        std::priority_queue<Entry,std::vector<Entry>,std::greater<Entry>> front;
        std::vector<int> order;
        order.reserve(points.size());
        int low=0;
        for (int i=0;i<int(points.size());i++) {
            auto& p=points[i];
            if (p.height<points[low].height) low=i;
            if (!p.terminal) continue;
            p.seen=true;
            const int x=i%width,y=i/width;
            bool bank=false;
            for (int dy=-1;dy<=1 && !bank;dy++) for (int dx=-1;dx<=1;dx++) {
                const int j=Index(x+dx,y+dy);
                if (j>=0 && !points[j].terminal) {bank=true;break;}
            }
            if (bank) front.emplace(p.height,i);
        }
        if (front.empty() && !points[low].seen) {
            points[low].terminal=points[low].seen=true;
            front.emplace(points[low].height,low);
        }
        const double pitch=circumference/n;
        std::vector<double> scale(height);
        for (int y=0;y<height;y++) scale[y]=EastScale(Centre(0,y).v,pitch);
        while (!front.empty()) {
            if (!(order.size()%2048)) Checkpoint();
            const auto [stage,k]=front.top();
            front.pop();
            auto& current=points[k];
            const int x=k%width,y=k/width;
            current.rank=int(order.size());
            order.push_back(k);
            double best=0.;
            for (int dy=-1;dy<=1;dy++) for (int dx=-1;dx<=1;dx++) {
                if (!dx && !dy) continue;
                const int j=Index(x+dx,y+dy);
                if (j<0) continue;
                auto& neighbour=points[j];
                if (!neighbour.seen) {
                    neighbour.seen=true;
                    const bool pole=global && (y+dy<0 || y+dy>=height);
                    neighbour.Direct(k,-dx,pole?dy:-dy);
                    front.emplace(std::max(stage,neighbour.height),j);
                } else if (!current.terminal && neighbour.rank>=0 && current.height>neighbour.height) {
                    const auto east=scale[y];
                    const auto length=dx==0?1.:dy==0?east:std::sqrt(1.+east*east);
                    const auto grade=(current.height-neighbour.height)/length;
                    if (grade>best) {best=grade;current.Direct(j,dx,dy);}
                }
            }
        }
        auto result=std::make_shared<Network>();
        result->links.resize(points.size());
        for (auto i=order.rbegin();i!=order.rend();++i) {
            const auto& p=points[*i];
            if (p.next>=0) points[p.next].amount+=p.amount;
            result->links[*i]={p.amount,p.dx,p.dy};
        }
        return result;
    }
};

struct Gate {int x,y;};
Gate Outlet(int level,int x,int y,const Drain& link) {
    const int n=1<<level;
    int best=0;
    if (!link.dx || !link.dy) {
        // Select the lowest saddle on the common edge in the full DEM.
        double minimum=std::numeric_limits<double>::infinity();
        const auto sample=[&](int i,int j) {
            Mirror(i,j,n);
            return Height((i+.5)/n,(j+.5)*2./n);
        };
        for (int i=0;i<branch;i++) {
            const int a=x*branch+(link.dx?(link.dx>0?branch-1:0):i);
            const int b=y*branch+(link.dy?(link.dy>0?branch-1:0):i);
            const auto saddle=std::max(sample(a,b),sample(a+link.dx,b+link.dy));
            if (saddle<minimum) {minimum=saddle;best=i;}
        }
    }
    const int u=x*branch+(link.dx?(link.dx>0?branch-1:0):best);
    const int v=y*branch+(link.dy?(link.dy>0?branch-1:0):best);
    return {u,v};
}

struct Catchment {
    std::shared_ptr<const Network> global;
    struct Block {Tile key{-1,0,0};std::shared_ptr<const Network> field;};
    std::array<Block,2> recent{};
    Catchment():global(Watersheds().Get(0,[]{
        Graph graph({globeLevel,0,0});
        graph.Read();
        return graph.Accumulate();
    },true)) {}
    Drain Get(int level,int x,int y) {
        const int n=1<<level;
        Mirror(x,y,n);
        if (level==globeLevel) return global->links[y*n+x];
        const Tile tile{level,x/branch,y/branch};
        auto& slot=recent[(level-globeLevel)/branchBits-1];
        if (slot.key!=tile) {
            slot.field=Networks().Get(tile,[&]{return Refine(tile);});
            slot.key=tile;
        }
        return slot.field->links[(y%branch)*branch+x%branch];
    }
    std::shared_ptr<Network> Refine(Tile tile) {
        const int level=tile.z-branchBits,n=1<<level;
        Graph patch(tile);
        patch.Read();
        const auto parent=Get(level,tile.x,tile.y);
        int outlet=-1;
        if (parent.Moves()) {
            const auto gate=Outlet(tile.z,tile.x,tile.y,parent);
            outlet=(gate.y%branch)*branch+gate.x%branch;
            auto& cell=patch.points[outlet];
            cell.terminal=true;
            cell.Direct(-1,parent.dx,parent.dy);
        }
        // Only parent arcs entering this block add upstream discharge. The
        // downstream position is computed from the source gate, not estimated
        // again by its neighbour.
        for (int dy=-1;dy<=1;dy++) for (int dx=-1;dx<=1;dx++) {
            if (!dx && !dy) continue;
            int x=tile.x+dx,y=tile.y+dy;
            Mirror(x,y,n);
            const auto link=Get(level,x,y);
            if (!link.Moves()) continue;
            int u=x+link.dx,v=y+link.dy;
            Mirror(u,v,n);
            if (u!=tile.x || v!=tile.y) continue;
            auto gate=Outlet(tile.z,x,y,link);
            gate.x+=link.dx;gate.y+=link.dy;
            Mirror(gate.x,gate.y,1<<tile.z);
            patch.points[(gate.y%branch)*branch+gate.x%branch].amount+=link.flow;
        }
        auto result=patch.Accumulate();
        if (outlet>=0) result->links[outlet]=parent;
        return result;
    }
};
} // namespace

struct Elevations::Field {
    Tile key;
    int n{},halo{},pitch{};
    double step{};
    std::vector<Node> points;
    std::array<double,4> rain{},temp{};
    explicit Field(Tile tile):key(tile) {
        const auto reference=Reference(key);
        n=(key.z>=10?128:96)>>Subdivision(key);
        halo=key.z>=12?16:5;
        pitch=n+1+2*halo;
        const double length=circumference/(1<<key.z);
        step=length/n;
        points.resize(std::size_t(pitch)*pitch);
        ReadLattice(HeightNodes(),key,n,halo,true,0.,[&](Geography p){return Form(p,step);},
            [&](int x,int y,std::span<const Node> row) {
                std::copy(row.begin(),row.end(),points.data()+y*pitch+x);
            });
        const auto climate=ClimateCells().Get(reference,[&]{return std::make_shared<ClimateCell>(reference);});
        rain=climate->rain;
        temp=climate->temperature;
    }
    double Mix(const std::array<double,4>& a,double x,double y) const {
        const int count=1<<Subdivision(key);
        const double u=(x+key.x%count)/count,v=(y+key.y%count)/count;
        return std::lerp(std::lerp(a[0],a[1],u),std::lerp(a[2],a[3],u),v);
    }
    double SampleAt(double u,double v,float Node::*field) const {
        const auto x=std::clamp(u*n,-halo+1.,n+halo-2.),y=std::clamp(v*n,-halo+1.,n+halo-2.);
        const auto i=int(std::floor(x)),j=int(std::floor(y));
        const auto row=[&](int k) {
            const auto* p=&points[(k+halo)*pitch+i+halo];
            return Curve(p[-1].*field,p[0].*field,p[1].*field,p[2].*field,x-i);
        };
        return Curve(row(j-1),row(j),row(j+1),row(j+2),y-j);
    }
    double HeightAt(double u,double v) const {
        return SampleAt(u,v,&Node::high);
    }
    Sample Read(double x,double y) const {
        const auto p=World(key,x,y);
        const double d=1./n;
        const double dhx=(HeightAt(x+d,y)-HeightAt(x-d,y))/(2*step*EastScale(p.v,step));
        const double dhy=(HeightAt(x,y+d)-HeightAt(x,y-d))/(2*step);
        const double rough=SampleAt(x,y,&Node::rough);
        const double grade=std::hypot(dhx,dhy);
        double height=HeightAt(x,y);
        if (Reference(key).z==14) {
            const auto s=Sphere(p);
            const double minor=Noise(s,20.,31061)*.8+Noise(s,8.,13121)*.35;
            height+=minor*std::clamp(grade*5.,.05,3.);
        }
        return {height,grade,SampleAt(x,y,&Node::base),SampleAt(x,y,&Node::range),rough,Reflectance(p.u,p.v)};
    }
};
Elevations::Elevations(Tile key):field_(std::make_unique<Field>(key)) {}
Elevations::~Elevations()=default;
Sample Elevations::At(double x,double y) const {return field_->Read(x,y);}
double Elevations::HeightAt(double x,double y) const {return field_->HeightAt(x,y);}
double Elevations::AnnualRain(double x,double y) const {return field_->Mix(field_->rain,x,y);}
double Elevations::AnnualTemperature(double x,double y) const {return field_->Mix(field_->temp,x,y);}
std::size_t Elevations::BytesUsed() const {return sizeof(Field)+field_->points.capacity()*sizeof(Node);}

// Adjacent tiles and all fine zooms query the same directed channels.
void Elevations::Tributaries(const Paint& paint) const {
    const auto key=field_->key;
    if (key.z<8) return;
    const int level=key.z>=12?channelLevel:channelLevel-branchBits;
    const int extent=1<<level,side=extent>>key.z;
    const auto point=[&](int i,int j) {
        int u=key.x*side+i,v=key.y*side+j;
        const bool inverted=v<0 || v>=extent/2;
        Mirror(u,v,extent);
        const auto seed=Hash(U32(u),U32(v),3173);
        const auto offset=.3+.4*Unit(Hash(seed,33,25));
        return Point{(i+.3+.4*Unit(seed))/side,(j+(inverted?1.-offset:offset))/side};
    };
    Catchment network;
    for (int j=-2;j<=side+1;j++) {
        Checkpoint();
        const auto scale=EastScale(World(key,0.,(j+.5)/side).v,circumference/extent);
        for (int i=-2;i<=side+1;i++) {
            const int gy=key.y*side+j;
            const auto link=network.Get(level,key.x*side+i,gy);
            if (!link.Moves() || link.flow<18.) continue;
            const double width=std::clamp(.64*std::sqrt(double(link.flow)),2.,148.);
            if (level<channelLevel && width<circumference*1./((1<<key.z)*256.)*.32) continue;
            const int dy=(gy<0 || gy>=extent/2)?-link.dy:link.dy;
            const auto a=point(i,j),b=point(i+link.dx,j+dy);
            const auto dx=(b.x-a.x)*scale,ds=b.y-a.y;
            const auto bend=std::min(.072,.24*scale);
            const auto mid=Point{(a.x+b.x)*.5+bend*ds/scale,(a.y+b.y)*.5-bend*dx};
            Path line;
            line.kind=Tributary;line.value=width;
            line.rings.push_back({a,mid,b});
            paint(line);
        }
    }
}
void ReduceTerrain(unsigned percent) {
    Networks().Reduce(percent);
    Watersheds().Reduce(percent);
    ClimateCells().Reduce(percent);
    HeightNodes().Reduce(percent);
}
} // namespace geography
