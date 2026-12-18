#pragma once
#include "terrain.hpp"
#include "window.hpp"

namespace geography {
template<class T> struct Patch {
    std::vector<T> values;
    std::size_t BytesUsed() const {return sizeof(*this)+values.capacity()*sizeof(T);}
};

// Cut the lattice at every possible start and end of neighbouring windows.
// Two readers covering the same samples obtain the same immutable patch.
// A private interior goes straight to the consumer, without a cache copy.
template<class T,class Compute,class Consume>
void ReadLattice(Window<Tile,Patch<T>>& pages,Tile key,int side,int border,
                 bool terminal,double offset,Compute compute,Consume consume) {
    const int extra=2*border+int(terminal);
    const int pitch=side+extra,cut=extra%side;
    const int world=(1<<key.z)*side;
    const auto length=[&](int start) {
        const int x=start%side;
        return std::min(pitch-start,x<cut?cut-x:side-x);
    };
    for (int y=0;y<pitch;) {
        const int h=length(y);
        for (int x=0;x<pitch;) {
            Checkpoint();
            const int w=length(x);
            const Tile address{key.z,(key.x*side+x-border+world)%world,key.y*side+y-border};
            const auto line=[&](int j,T* out) {
                Checkpoint();
                for (int i=0;i<w;i++) {
                    const auto p=World({key.z,0,0},(address.x+i+offset)/side,(address.y+j+offset)/side);
                    out[i]=compute(p);
                }
            };
            if (extra<side && x==extra && y==extra) {
                std::vector<T> row(static_cast<std::size_t>(w));
                for (int j=0;j<h;j++) {
                    line(j,row.data());
                    consume(x,y+j,std::span<const T>(row));
                }
            } else {
                auto shared=pages.Get(address,[&]{
                    auto storage=std::make_shared<Patch<T>>();
                    storage->values.resize(std::size_t(w)*h);
                    for (int j=0;j<h;j++) line(j,storage->values.data()+j*w);
                    return storage;
                });
                for (int j=0;j<h;j++)
                    consume(x,y+j,std::span<const T>(shared->values.data()+j*w,static_cast<std::size_t>(w)));
            }
            x+=w;
        }
        y+=h;
    }
}
} // namespace geography
