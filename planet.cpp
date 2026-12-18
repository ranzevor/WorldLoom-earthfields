#include <bit>
#include "basis.hpp"
#include "window.hpp"

#include <cstring>

namespace geography {
namespace {
using View=std::span<const Byte>;
struct Stream {
    View bytes;
    View Part(std::size_t count) {
        if (count>bytes.size()) throw Failure("作品中的地形块不完整");
        const auto part=bytes.first(count);
        bytes=bytes.subspan(count);
        return part;
    }
    U32 Integer() {
        U32 value{};
        std::memcpy(&value,Part(4).data(),4);
        return value;
    }
    U32 Var() {
        U32 n{};
        for (int shift=0;shift<32;shift+=7) {
            const auto a=Part(1)[0];
            n|=U32(a&127)<<shift;
            if (a<128) return n;
        }
        throw Failure("海岸增量编码错误");
    }
    int Delta() {
        const auto v=Var();
        return int(v>>1)^(-int(v&1));
    }
};
template<class T> T Read(View data,std::size_t index) {
    T result{};
    if (index>=data.size()/sizeof(T)) throw Failure("地形块索引无效");
    std::memcpy(&result,data.data()+index*sizeof(T),sizeof(T));
    return result;
}
constexpr int blockSide=120;
constexpr int across=180,down=90;
class HeightPage {
    std::array<std::int16_t,blockSide*blockSide> heights_{};
public:
    explicit HeightPage(View page) {
        if (page.size()<225) throw Failure("局部高程数据不完整");
        const auto widths=page.first(225);
        auto packed=page.subspan(225);
        // Reconstruct the same plane-relative increments used by the packer.
        // Every 8 x 8 group has its own bit width, including zero on flats.
        for (int by=0;by<15;by++) for (int bx=0;bx<15;bx++) {
            if (bx==0) Checkpoint();
            const unsigned bits=widths[by*15+bx];
            if (bits>17 || packed.size()<bits*8) throw Failure("局部高程的残差编码无效");
            const auto mask=(1u<<bits)-1;
            U32 pending=0;
            unsigned count=0,cursor=0;
            for (int j=by*8;j<by*8+8;j++) for (int i=bx*8;i<bx*8+8;i++) {
                while (count<bits) {pending|=U32(packed[cursor++])<<count;count+=8;}
                const auto z=pending&mask;
                pending>>=bits;count-=bits;
                const int delta=int(z>>1)^(-int(z&1));
                const int k=j*blockSide+i;
                const int left=i?heights_[k-1]:0,up=j?heights_[k-blockSide]:0;
                const int corner=i && j?heights_[k-blockSide-1]:0;
                heights_[k]=static_cast<std::int16_t>(std::clamp(left+up-corner,std::min(left,up),std::max(left,up))+delta);
            }
            packed=packed.subspan(cursor);
        }
    }
    double Value(int x,int y) const {return heights_[y*blockSide+x]*.5;}
    std::size_t BytesUsed() const {return sizeof(*this);}
};

Window<int,HeightPage>& HeightPages() {
    static Window<int,HeightPage> pages(24u<<20);
    return pages;
}
class Relief {
    std::array<Asset,12> strips_;
    View Block(int x,int y) const {
        const auto id=(y/15)*2+x/90;
        const auto& strip=strips_.at(id);
        constexpr auto header=16+1351*sizeof(U32);
        const auto directory=Portion(strip,0,header);
        if (Read<U32>(directory,0)!=0x35504c57u || Read<U32>(directory,1)!=unsigned(id) ||
            Read<U32>(directory,2)!=90 || Read<U32>(directory,3)!=15)
            throw Failure("高程索引格式不匹配");
        const auto k=(y%15)*90+x%90;
        const auto first=Read<U32>(directory,k+4),end=Read<U32>(directory,k+5);
        if (first>end || end>strip.bytes-header) throw Failure("高程块边界无效");
        return Portion(strip,header+first,end-first);
    }
    static View Overview() {
        static const auto overview=[]{
            Stream file{Whole("overview.wlo")};
            if (file.Integer()!=0x354f4c57u || file.Integer()!=2700 ||
                file.Integer()!=1350 || file.Integer()!=8) throw Failure("概览高程库不可用");
            return file.Part(2700*1350*sizeof(std::int16_t));
        }();
        return overview;
    }
    double Point(int x,int y,bool coarse) const {
        const int side=coarse?15:120;
        Mirror(x,y,across*side);
        const int bx=x/side,by=y/side;
        if (coarse) return .5*Read<std::int16_t>(Overview(),y*2700+x);
        const int key=by*across+bx;
        auto* slot=Survey::current?&Survey::current->heights[(by%2)*2+bx%2]:nullptr;
        std::shared_ptr<const HeightPage> page;
        if (slot && slot->key==key) page=std::static_pointer_cast<const HeightPage>(slot->page);
        if (!page) {
            page=HeightPages().Get(key,[&]{return std::make_shared<HeightPage>(Block(bx,by));});
            if (slot) *slot={key,page};
        }
        return page->Value(x%side,y%side);
    }
public:
    Relief() {
        for (unsigned i=0;i<strips_.size();++i)
            strips_[i]=Resource(std::string("height-")+(i<10?"0":"")+std::to_string(i)+".wlp");
    }
    double At(double u,double v,bool coarse) const {
        const auto w=coarse?2700.:21600.;
        const auto x=(u-std::floor(u))*w-.5,y=v*w*.5-.5;
        const int i=int(std::floor(x)),j=int(std::floor(y));
        const auto a=std::lerp(Point(i,j,coarse),Point(i+1,j,coarse),x-i);
        const auto b=std::lerp(Point(i,j+1,coarse),Point(i+1,j+1,coarse),x-i);
        return std::lerp(a,b,y-j);
    }
};

class SurfaceData {
    std::array<Asset,6> bands_;
    View colours_;
    Spectrum Point(int x,int y) const {
        int i=x,j=y;
        Mirror(i,j,10800);
        const auto offset=16u+(j<900?4096u*3:0u)+2u*((j%900)*10800+i);
        const auto index=Read<std::uint16_t>(Portion(bands_[j/900],offset,2),0);
        const int k=3*(index&4095);
        return {colours_[k]/255.,colours_[k+1]/255.,colours_[k+2]/255.,(index>>12)/15.};
    }
public:
    SurfaceData() {
        for (unsigned i=0;i<bands_.size();i++) {
            bands_[i]=Resource("surface-0"+std::to_string(i)+".wls");
            Stream header{Portion(bands_[i],0,16)};
            if (header.Integer()!=0x34534c57u || header.Integer()!=i ||
                header.Integer()!=10800 || header.Integer()!=900) throw Failure("地表观测索引格式不匹配");
            if (!i) colours_=Portion(bands_[i],16,4096*3);
        }
    }
    Spectrum At(double u,double v) const {
        const double x=(u-std::floor(u))*10800.-.5,y=std::clamp(v,0.,1.)*5400.-.5;
        const int i=int(std::floor(x)),j=int(std::floor(y));
        const auto a=Point(i,j),b=Point(i+1,j),c=Point(i,j+1),d=Point(i+1,j+1);
        const auto blend=[&](double Spectrum::*value) {
            return std::lerp(std::lerp(a.*value,b.*value,x-i),std::lerp(c.*value,d.*value,x-i),y-j);
        };
        return {blend(&Spectrum::red),blend(&Spectrum::green),blend(&Spectrum::blue),blend(&Spectrum::light)};
    }
};
// Link clipped rings along shared boundaries. Ring offsets refer directly
// to the offline stream, so no second copy of the vertices is retained.
constexpr int units=2048,turn=360*units;
constexpr double coastRows=180.*units;
struct Datum {
    double metres{};
    std::size_t BytesUsed() const {return sizeof(*this);}
};
Window<Word,Datum>& WaterLevels() {
    static Window<Word,Datum> pool(384u<<10);
    return pool;
}

class Rings {
    struct Part {U32 offset,root,next;};
    View stream_;
    std::vector<Part> parts_{{0,0,0}};
    struct Border {int line,first,last;U32 id;};
    std::vector<Border> seams_;
    U32 Root(U32 id) {
        while (parts_[id].root!=id) {
            parts_[id].root=parts_[parts_[id].root].root;
            id=parts_[id].root;
        }
        return id;
    }
    void Join(U32 a,U32 b) {
        a=Root(a);b=Root(b);
        if (a==b) return;
        if (a>b) std::swap(a,b);
        parts_[b].root=a;
        std::swap(parts_[a].next,parts_[b].next);
    }
public:
    void Start(View source) {stream_=source;}
    U32 Add(View source) {
        const auto id=static_cast<U32>(parts_.size());
        parts_.push_back({static_cast<U32>(stream_.size()-source.size()),id,id});
        return id;
    }
    void Edge(int x,int y,int u,int v,U32 id) {
        if (x==u && y!=v)
            seams_.push_back({(x%turn+turn)%turn,std::min(y,v),std::max(y,v),id});
        else if (y==v && x!=u)
            seams_.push_back({-1-y,std::min(x,u),std::max(x,u),id});
    }
    void Connect() {
        std::sort(seams_.begin(),seams_.end(),[](const Border& a,const Border& b) {
            return a.line==b.line?a.first<b.first:a.line<b.line;
        });
        Border span{};
        for (const auto edge:seams_) {
            if (span.id && span.line==edge.line && span.last>edge.first) {
                Join(span.id,edge.id);
                span.last=std::max(span.last,edge.last);
            } else span=edge;
        }
        std::vector<Border>().swap(seams_);
        for (U32 i=1;i<parts_.size();i++) parts_[i].root=Root(i);
    }
    U32 Label(U32 id) const {return parts_[id].root;}
    double Level(U32 root) const {
        return WaterLevels().Get(Word(root),[&] {
            // A fixed number of quantiles along the entire shoreline bounds
            // high-resolution reads even for a very long compound perimeter.
            Word total=0;
            auto id=root;
            do {
                Stream data{stream_.subspan(parts_[id].offset)};
                total+=data.Var();
                id=parts_[id].next;
            } while (id!=root);
            const auto count=std::min<Word>(total,41);
            std::array<double,41> levels{};
            Word index=0,n=0;
            id=root;
            do {
                Stream data{stream_.subspan(parts_[id].offset)};
                const auto points=data.Var();
                int x=0,y=0;
                for (U32 i=0;i<points && n<count;i++,index++) {
                    if ((i&1023)==0) Checkpoint();
                    x+=data.Delta();y+=data.Delta();
                    if (index==(2*n+1)*total/(2*count))
                        levels[n++]=Height(double(x)/turn,double(y)/coastRows);
                }
                id=parts_[id].next;
            } while (id!=root && n<count);
            if (!n) throw Failure("湖岸轮廓缺少高程采样点");
            const auto middle=levels.begin()+static_cast<std::ptrdiff_t>((n-1)*2/5);
            std::nth_element(levels.begin(),middle,levels.begin()+static_cast<std::ptrdiff_t>(n));
            return std::make_shared<Datum>(Datum{*middle});
        })->metres;
    }
};

struct Cross {double x;U32 ring;};
class Outlines {
    static constexpr int band=128,count=180*units/band;
    struct Segment {int x,y,dx,dy;};
    std::array<std::vector<Segment>,count> lines_;
    std::vector<std::vector<U32>> owners_;
    void Edge(int x0,int y0,int x1,int y1,U32 ring) {
        if (y0==y1) return;
        if (y0>y1) {std::swap(x0,x1);std::swap(y0,y1);}
        const int a=std::max(0,y0/band),b=std::min(count-1,(y1-1)/band);
        for (int k=a;k<=b;++k) {
            lines_[k].push_back({x0,y0,x1-x0,y1-y0});
            if (ring) owners_[k].push_back(ring);
        }
    }
public:
    void Read(Stream& input,Rings* rings=nullptr) {
        if (rings) {rings->Start(input.bytes);owners_.resize(count);}
        for (;;) {
            Checkpoint();
            const auto src=input.bytes;
            const auto points=input.Var();
            if (!points) break;
            const auto id=rings?rings->Add(src):0u;
            const int x0=input.Delta(),y0=input.Delta();
            int x=x0,y=y0,previous=x0;
            const auto edge=[&](int nx,int ny) {
                int u=nx;
                if (rings) {
                    u+=int(std::round(double(previous-nx)/turn))*turn;
                    rings->Edge(previous,y,u,ny,id);
                }
                Edge(previous,y,u,ny,id);
                previous=u;x=nx;y=ny;
            };
            for (U32 j=1;j<points;j++) {
                const int nx=x+input.Delta(),ny=y+input.Delta();
                edge(nx,ny);
            }
            edge(x0,y0);
        }
        if (rings) rings->Connect();
    }
    void Crossings(double y,std::vector<double>& output) const {
        const int row=std::clamp(int(y/band),0,count-1);
        for (const auto& s:lines_[row])
            if (s.y<=y && s.y+s.dy>y) output.push_back(s.x+(y-s.y)*s.dx/s.dy);
        std::sort(output.begin(),output.end());
    }
    void Lakes(double y,const Rings& rings,std::vector<Cross>& out,U32& initial) const {
        const int row=std::clamp(int(y/band),0,count-1);
        std::vector<U32> active;
        const auto toggle=[&](U32 id) {
            const auto p=std::find(active.begin(),active.end(),id);
            if (p==active.end()) active.push_back(id);
            else active.erase(p);
        };
        const auto label=[&] {return active.size()%2?rings.Label(active.back()):0u;};
        for (std::size_t i=0;i<lines_[row].size();i++) {
            const auto& s=lines_[row][i];
            if (s.y>y || s.y+s.dy<=y) continue;
            const auto id=owners_[row][i];
            double x=s.x+(y-s.y)*s.dx/s.dy;
            if (x<0. || x>turn) {
                toggle(id);
                x-=std::floor(x/turn)*turn;
            }
            out.push_back({x,id});
        }
        initial=label();
        std::sort(out.begin(),out.end(),[](Cross a,Cross b){return a.x==b.x?a.ring<b.ring:a.x<b.x;});
        for (auto& hit:out) {toggle(hit.ring);hit.ring=label();}
    }
};
struct Intersections {
    std::array<std::vector<double>,2> hits;
    std::vector<Cross> lakes;
    U32 initial{};
    std::size_t BytesUsed() const {
        auto bytes=sizeof(*this)+sizeof(Cross)*lakes.capacity();
        for (const auto& row:hits) bytes+=sizeof(double)*row.capacity();
        return bytes;
    }
};
Window<Word,Intersections>& CrossingRows() {
    static Window<Word,Intersections> pool(2u<<20);
    return pool;
}

struct Cover {unsigned kind;U32 ring;};
class Boundary {
    std::array<Outlines,3> outlines_;
    Rings rings_;
public:
    Boundary() {
        Stream input{Whole("coasts.wlc")};
        if (input.Integer()!=0x31434c57u) throw Failure("海陆轮廓格式不匹配");
        outlines_[0].Read(input);outlines_[1].Read(input);outlines_[2].Read(input,&rings_);
    }
    Cover At(double u,double v) const {
        struct Line {double v=-1,lo=0,hi=0;Cover cover{};};
        thread_local Line scan;
        u-=std::floor(u);v=std::clamp(v,0.,1.);
        const double x=u*turn;
        if (v==scan.v && x>=scan.lo && x<scan.hi) return scan.cover;
        auto* local=Survey::current;
        std::shared_ptr<const Intersections> line;
        if (local && local->v==v) line=std::static_pointer_cast<const Intersections>(local->row);
        if (!line) {
            line=CrossingRows().Get(std::bit_cast<Word>(v),[&] {
                auto out=std::make_shared<Intersections>();
                const double y=std::min(v*coastRows,std::nextafter(coastRows,0.));
                for (int i=0;i<2;i++) outlines_[i].Crossings(y,out->hits[i]);
                outlines_[2].Lakes(y,rings_,out->lakes,out->initial);
                return out;
            });
            if (local) {local->v=v;local->row=line;}
        }
        scan.v=v;scan.lo=0.;scan.hi=turn;
        const auto contains=[&](int layer) {
            const auto& hits=line->hits[layer];
            const auto it=std::upper_bound(hits.begin(),hits.end(),x);
            if (it!=hits.end()) scan.hi=std::min(scan.hi,*it);
            if (it!=hits.begin()) scan.lo=std::max(scan.lo,*(it-1));
            return ((it-hits.begin())&1)!=0;
        };
        const auto& lake=line->lakes;
        const auto hit=std::upper_bound(lake.begin(),lake.end(),x,[](double a,Cross b){return a<b.x;});
        if (hit!=lake.end()) scan.hi=std::min(scan.hi,hit->x);
        if (hit!=lake.begin()) scan.lo=std::max(scan.lo,(hit-1)->x);
        const U32 id=hit==lake.begin()?line->initial:(hit-1)->ring;
        scan.cover={id?Lake:(contains(0) || contains(1)?Wild:Sea),id};
        return scan.cover;
    }
    double Stage(U32 id) const {
        if (!id) throw Failure("湖面采样点不属于闭合水体");
        struct Recent {U32 id{};double level{};};
        thread_local Recent last;
        if (last.id!=id) last={id,rings_.Level(id)};
        return last.level;
    }
};
const Boundary& Shores() {
    static const Boundary boundary;
    return boundary;
}
} // namespace

void ReducePlanet(unsigned percent) {
    WaterLevels().Reduce(percent);
    CrossingRows().Reduce(percent);
    HeightPages().Reduce(percent);
}
double Height(double u,double v,bool overview) {
    static const Relief relief;
    return relief.At(u,v,overview);
}
unsigned WaterMask(double u,double v) {
    return Shores().At(u,v).kind;
}
double LakeStage(double u,double v) {
    const auto& coast=Shores();
    return coast.Stage(coast.At(u,v).ring);
}
Spectrum Reflectance(double u,double v) {
    static const SurfaceData observations;
    struct Last {double x=-2,y=-2;Spectrum sample{};};
    thread_local Last last;
    if (last.x!=u || last.y!=v) {
        last.sample=observations.At(u,v);
        last.x=u;last.y=v;
    }
    return last.sample;
}

Ground Planet(double u,double v,bool overview) {
    const auto cover=Shores().At(u,v);
    const auto use=cover.kind;
    const auto raw=use==Lake?Shores().Stage(cover.ring):Height(u,v,overview);
    const double h=use==Sea?std::min(-1.,raw):raw;
    return {h,0,255,use,0,0,Globe,use==Sea,false};
}
} // namespace geography
