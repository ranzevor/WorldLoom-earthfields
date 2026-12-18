#include "terrain.hpp"
#include "window.hpp"

#include <cstring>
namespace geography {
namespace {
struct Reader {
    std::span<const Byte> data;
    template<typename T> T Pop() {
        if (data.size()<sizeof(T)) throw Failure("地理要素数据不完整");
        T result{};std::memcpy(&result,data.data(),sizeof(T));
        data=data.subspan(sizeof(T));return result;
    }
    U32 Var() {
        U32 x=0;
        for (int shift=0;shift<=28;shift+=7) {
            const auto b=Pop<Byte>();
            x|=U32(b&127)<<shift;
            if (b<128) return x;
        }
        throw Failure("地图几何路径无效");
    }
    int Step() {const U32 x=Var();return int(x>>1)^(-int(x&1));}
};
struct Rect {
    int left,top,right,bottom;
    bool Meets(const Rect& b) const {
        return left<=b.right && right>=b.left && top<=b.bottom && bottom>=b.top;
    }
};
struct Item {Rect area;U32 offset,length;};
struct Node {Rect area;U32 start,end,left,right;};
static_assert(sizeof(Item)==24 && sizeof(Node)==32);
struct View {
    Rect area;
    double u,v,span;
};
struct Candidate {
    U32 id;
    Item item;
};
struct Candidates {
    std::vector<Candidate> list;
    std::size_t BytesUsed() const {return sizeof(*this)+list.capacity()*sizeof(Candidate);}
};
struct Vertex {int x,y;};
struct Shape {
    unsigned kind{};
    double value{};
    std::vector<std::vector<Vertex>> rings;
    std::size_t BytesUsed() const {
        auto bytes=sizeof(*this)+rings.capacity()*sizeof(std::vector<Vertex>);
        for (const auto& ring:rings) bytes+=ring.capacity()*sizeof(Vertex);
        return bytes;
    }
};
Window<Tile,Candidates>& Regions() {
    static Window<Tile,Candidates> store(4u<<20);
    return store;
}
Window<int,Shape>& Geometry() {
    static Window<int,Shape> store(12u<<20);
    return store;
}

class Features {
    Asset file_=Resource("features.wln");
    int scale_{};
    U32 count_{},groups_{};
    Word items_{},first_{};

    template<class T>
    T Record(Word start,U32 size,U32 i) const {
        if (i>=size) throw Failure("地理要素索引越界");
        Reader entry{Portion(file_,start+Word(i)*sizeof(T),sizeof(T))};
        return entry.Pop<T>();
    }
    std::shared_ptr<Shape> Decode(const Item& item) const {
        Reader record{Portion(file_,first_+item.offset,item.length)};
        auto shape=std::make_shared<Shape>();
        shape->kind=record.Pop<Byte>();shape->value=record.Pop<float>();
        const auto count=record.Var();
        if (count>record.data.size()) throw Failure("要素轮廓数量无效");
        shape->rings.reserve(count);
        for (unsigned j=0;j<count;j++) {
            const auto points=record.Var();
            if (points>record.data.size()/2) throw Failure("要素轮廓坐标不完整");
            auto& ring=shape->rings.emplace_back();
            ring.reserve(points);
            int x=item.area.left,y=item.area.top;
            for (unsigned i=0;i<points;i++) {
                if (!(i%512)) Checkpoint();
                x+=record.Step();y+=record.Step();
                ring.push_back({x,y});
            }
        }
        return shape;
    }
    void PaintItem(const Candidate& candidate,const View& view,const Paint& paint) const {
        const auto& item=candidate.item;
        auto source=Geometry().Get(int(candidate.id),[&]{return Decode(item);});
        Path path;
        path.kind=source->kind;path.value=source->value;
        path.rings.reserve(source->rings.size());
        const bool wraps=item.area.right-item.area.left>180*scale_;
        for (const auto& original:source->rings) {
            auto& ring=path.rings.emplace_back();
            ring.reserve(original.size());
            for (const auto p:original) {
                if (!(ring.size()%512)) Checkpoint();
                auto tx=(p.x-view.u)/view.span;
                if (wraps) {
                    const auto around=ring.empty()?.5:ring.back().x;
                    tx=around+std::remainder(tx-around,360.*scale_/view.span);
                }
                ring.push_back({tx,(p.y-view.v)/view.span});
            }
        }
        if (!path.rings.empty() && !path.rings.front().empty()) paint(path);
    }
    void Visit(U32 i,const Rect& area,Candidates& selection) const {
        Checkpoint();
        const auto node=Record<Node>(16,groups_,i);
        if (!node.area.Meets(area)) return;
        if (node.left) {
            if (node.left<=i || node.right<=i) throw Failure("空间索引顺序无效");
            Visit(node.left,area,selection);Visit(node.right,area,selection);return;
        }
        if (node.end>count_ || node.start>node.end) throw Failure("叶节点范围无效");
        for (auto k=node.start;k<node.end;k++) {
            const auto item=Record<Item>(items_,count_,k);
            if (item.area.Meets(area)) selection.list.push_back({k,item});
        }
    }
public:
    Features() {
        Reader src{Portion(file_,0,16)};
        if (src.Pop<U32>()!=0x354e4c57u) throw Failure("全球要素格式不匹配");
        scale_=int(src.Pop<U32>());
        count_=src.Pop<U32>();groups_=src.Pop<U32>();
        items_=16+Word(groups_)*sizeof(Node);
        first_=items_+Word(count_)*sizeof(Item);
        if (scale_<=0 || scale_>1000000 || !count_ || !groups_ || first_>file_.bytes)
            throw Failure("地图索引范围无效");
    }
    void Query(Tile key,double margin,const Paint& paint) const {
        const auto circle=360.*scale_,extent=circle/(1<<key.z);
        const auto padding=std::max(margin*extent,circle*85./circumference);
        const auto north=key.y*extent,start=key.x*extent;
        const auto parent=Reference(key);
        const auto parentSpan=circle/(1<<parent.z);
        const double nearest=std::max(0.,std::min(parent.y*parentSpan,
            circle*.5-(parent.y+1)*parentSpan)-padding);
        const double pad=std::min(circle*.5,std::max(padding,circle*85./
            (circumference*EastScale(nearest*2./circle,circumference/((1<<key.z)*256.)))));
        const auto box=[&](double west,double top,double size) {
            return Rect{int(std::floor(west-pad)),int(std::floor(top-padding)),
                        int(std::ceil(west+size+pad)),int(std::ceil(top+size+padding))};
        };
        const auto query=[&](int wrap) {
            const auto west=start+circle*wrap;
            const View view{box(west,north,extent),west,north,extent};
            const Tile region{key.z,parent.x+(1<<parent.z)*wrap,parent.y};
            const auto candidates=Regions().Get(region,[&]{
                auto out=std::make_shared<Candidates>();
                const double span=parentSpan;
                Visit(0,box(region.x*span,region.y*span,span),*out);
                return out;
            });
            for (const auto& item:candidates->list)
                if (item.item.area.Meets(view.area)) PaintItem(item,view,paint);
        };
        query(0);
        const double wrapDistance=pad+scale_*23.;
        if (start<wrapDistance) query(1);
        if (start+extent+wrapDistance>=circle) query(-1);
    }
};
} // namespace
void ReducePaths(unsigned percent) {
    Regions().Reduce(percent);
    Geometry().Reduce(percent);
}
void Paths(Tile key,double margin,const Paint& draw) {
    static const Features atlas;
    atlas.Query(key,margin,draw);
}
} // namespace geography
