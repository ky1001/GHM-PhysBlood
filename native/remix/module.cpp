#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>
#include <memory>
#include <string>
#include <cstdint>
#include "remix_c.h"
#include "GarrysMod/Lua/Interface.h"
#include "kernel.h"
#include <cstring>

using Microsoft::WRL::ComPtr;
using namespace GarrysMod::Lua;
using ILua = GarrysMod::Lua::ILuaBase;
namespace fs=std::filesystem;
#include "relief.h"
namespace {
static float at(ILua* l,int i,int j);
struct FloorMap{
    relief::Projection cells[49];
    float scale=1;
    const relief::Projection& find(float x,float y)const{
        if(scale==0)return cells[0];
        auto index=[&](float a){return int(std::clamp(std::floor(3.5f+a*scale),0.f,6.f));};
        return cells[index(y)*7+index(x)];
    }
};
constexpr int N=64, Rays=24, MaxTiles=16;
constexpr float Pi=3.14159265359f;
struct V {
    float x,y,z;
    V operator+(V v)const{return {x+v.x,y+v.y,z+v.z};}
    V operator*(float v)const{return {x*v,y*v,z*v};}
    V unit()const{return *this*(1.f/std::sqrt(std::max(.000001f,x*x+y*y+z*z)));}
};
struct F {float x,y,z,w;};
struct Params { F c[20]; };
struct Input {
    int id,frame,bt;
    float time,vol,target,oxy,wet,dx,dy;
    V pos,u,v,n;
    float rr[Rays],slope[Rays];
    ILua* grid=nullptr; int revision=0;
    Params params;
};
struct Texture {
    ComPtr<ID3D11Texture2D> t;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
};
struct Tile {
    int id=0,frame=-1,side=0,steps=0;
    float first=0,last=0,refresh=0,vol=0,scale=0;
    bool pending=false,settled=false,priority=false;
    int waiting=0,gridVersion=0;
    float peak=0,mass=0,flow=0;
    std::unique_ptr<FloorMap> grid;
    Texture layers[2][3],force;
    ComPtr<ID3D11Texture2D> stage;
    remixapi_MeshHandle mesh=nullptr;
    unsigned revision=0;
};
constexpr float Pitch=.16f, Span=60*Pitch;
constexpr int WallCap=48;
static float dot(V a,V b){return a.x*b.x+a.y*b.y+a.z*b.z;}
struct Wall : Tile {
    V normal{},u{},v{},base{};
    int ix=0,iy=0,bt=0;
    float plane=0,until=0,pin=.06f,seen=0,rate=4,invDry=.001f;
    bool dirty=false;
    std::array<F,N*N> drops{};
    std::array<uint8_t,N*N> runoff{};
    float coverageAt(V pos)const{
        V rel=pos+base*(-1);
        float x=dot(rel,u)/Pitch+2.f,y=dot(rel,v)/Pitch+2.f;
        if(x<2.f||y<2.f||x>=N-2||y>=N-2)return 0;
        int k=int(x)+N*int(y);
        float a=x-int(x),b=y-int(y);
        return ((runoff[k]*(1.f-a)+runoff[k+1]*a)*(1.f-b)
               +(runoff[k+N]*(1.f-a)+runoff[k+N+1]*a)*b)/255.f;
    }
    struct Substrate{float bed=0,rough=.5f;};
    std::array<Substrate,N*N> substrate{};
    int left=N,right=0,top=N,bottom=0;
    unsigned stamp[2]{};
};
struct Mark{
    V pos,n,u;
    float hu,hv,u0,u1,v0,v1,flip,h,oxygen,now,dry,pin,speed;
    int mask,bt;
    relief::Projection projection;
};
static V cross(V a,V b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
static float sat(float a){return std::clamp(a,0.f,1.f);}
struct WallStats {
    unsigned accepted=0,limited=0,ticks=0,reads=0,draws=0,builds=0,errors=0,edges=0,reused=0,dried=0;
};
struct Stats {
    int frames=0,draws=0,builds=0,dispatch=0,adds=0,reads=0,busy=0,failed=0,live=0,evicted=0;
    float peak=0,mass=0,flow=0;
};
using Vert=remixapi_HardcodedVertex;
#include "spray.h"
struct Renderer {
    unsigned char alphaMasks[52][128*128];
    Spray air;
    relief::Cache maps;
    relief::Projection projection(ILua* l,int table,int j){
        auto map=maps.get(int(at(l,table,j)));
        if(!map)return {};
        return {map,at(l,table,j+1),at(l,table,j+2),at(l,table,j+3),at(l,table,j+4),at(l,table,j+5),at(l,table,j+6)};
    }
    HMODULE host=nullptr;
    remixapi_Interface api{};
    remixapi_MaterialHandle film=nullptr,liquid=nullptr,wetWall=nullptr;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11ComputeShader> step,deposit;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> point,linear;
    std::array<std::unique_ptr<Tile>,MaxTiles> tiles;
    std::vector<Vert> vertices,glaze;
    std::vector<uint32_t> indices,coatIndices;
    std::vector<float> saturation;
    std::vector<F> cells=std::vector<F>(N*N);
    Stats stats;
    Stats snapshot() const {
        Stats all=stats;
        for(const auto& t:tiles)if(t){
            all.peak=std::max(all.peak,t->peak);
            all.mass+=t->mass;
            all.flow+=t->flow;
        }
        return all;
    }
    int frame=-1,updates=0,reserved=0,added=0;
    bool ready=false;
    char status[180]="not started";
    std::wstring albedo,rough,wallRough,bodyColor,wallColor;
    std::array<float,N*N> wallCoverage{},wallDepth{},wallSurface{};
    void check(long result,const char* stage) {
        if(result) {
            snprintf(status,sizeof status,"%s failed 0x%08lx",stage,result);
            throw 1;
        }
    }
    std::array<std::unique_ptr<Wall>,WallCap> walls;
    ComPtr<ID3D11ComputeShader> wallStep;
    WallStats ws;
    int wallFrame=-1,cursor=0;
    unsigned serial=0;
    void clearWalls(unsigned through=0,int group=0){
        for(auto& p:walls)if(p){
            if(through){
                if(p->stamp[group]<=through)p->stamp[group]=0;
                if(p->stamp[0]||p->stamp[1])continue;
            }
            discard(*p);p.reset();
        }
        if(!through){wallFrame=-1;cursor=0;}
    }
    Wall* wallFor(int i,int j,const Mark& s,V u,V v,float d){
        int empty=-1,spare=-1; float priority=1.5f;
        for(int k=0;k<WallCap;k++){
            const auto& p=walls[k];
            if(!p){if(empty<0)empty=k;continue;}
            if(p->ix==i&&p->iy==j&&p->bt==s.bt&&std::abs(p->plane-d)<.07f&&dot(p->normal,s.n)>.999999f)return p.get();
            float age=s.now-p->first;
            if(age>1.5f && s.now-p->seen>.35f)age+=60;
            if(age>priority && age>2.5f){priority=age;spare=k;}
        }
        if(empty<0){
            if(spare<0)return nullptr;
            empty=spare;discard(*walls[empty]);ws.reused++;
        }
        auto& p=walls[empty];p=std::make_unique<Wall>();
        p->id=empty+1;p->ix=i;p->iy=j;p->bt=s.bt;p->normal=s.n;p->u=u;p->v=v;p->plane=d;
        p->base=s.n*d+u*(i*Span)+v*(j*Span);p->last=s.now;
        return p.get();
    }
    unsigned mark(const Mark& s){
        if(!wallStep||!ready||!alive())return 0;
        V u=cross({0,0,-1},s.n).unit(),v=cross(s.n,u);
        V along=s.u,across=cross(s.n,s.u);
        float ax=dot(u,along),ay=dot(v,along),bx=dot(u,across),by=dot(v,across);
        float px=dot(s.pos,u),py=dot(s.pos,v),d=dot(s.pos,s.n);
        if(s.mask==7&&s.n.z>.7f)d-=.021f;
        static constexpr float core[]={.30f,.53f,.56f,.63f,.38f,.46f,.893f};
        const float q=s.mask<=6?core[s.mask]:s.mask==14?.75f:0.f;
        const float size=q*std::sqrt(s.hu*s.hv);
        const bool bead=q>0 && s.mask!=6 && size<.45f;
        const float er=bead?std::max(.173f,size*1.197f):0.f;
        const bool capsule=s.mask==7;
        const float reach=bead?3.f*er:capsule?.25f:s.mask==6?.16f+.42f*size:.16f;
        float ex=std::abs(ax)*s.hu+std::abs(bx)*s.hv+reach,ey=std::abs(ay)*s.hu+std::abs(by)*s.hv+reach;
        int x0=int(std::floor((px-ex-.32f)/Span)),x1=int(std::floor((px+ex+.32f)/Span));
        int y0=int(std::floor((py-ey-.32f)/Span)),y1=int(std::floor((py+ey+.32f)/Span));
        const auto* mask=alphaMasks[s.mask];
        bool hit=false;
        ++serial;
        for(int j=y0;j<=y1;++j)for(int i=x0;i<=x1;++i){
            float ox=i*Span-px,oy=j*Span-py;
            int l=std::max(0,int(std::floor((-ex-ox)/Pitch))+2),r=std::min(N-1,int(std::ceil((ex-ox)/Pitch))+2);
            int top=std::max(0,int(std::floor((-ey-oy)/Pitch))+2),bot=std::min(N-1,int(std::ceil((ey-oy)/Pitch))+2);
            Wall* w=nullptr;
            for(int y=top;y<=bot;++y)for(int x=l;x<=r;++x){
                float xx=ox+(x-2)*Pitch,yy=oy+(y-2)*Pitch;
                float a=(ax*xx+ay*yy)/s.hu,b=(bx*xx+by*yy)/s.hv;
                float m;
                if(bead){
                    if((a<s.u0&&s.u0>-.999f)||(a>s.u1&&s.u1<.999f)||(b<s.v0&&s.v0>-.999f)||(b>s.v1&&s.v1<.999f))continue;
                    float dy=(yy-.36f*er)/(1.49f*er);
                    float dx=(xx+.112f*dy*er*std::sin(.71f*px-.53f*py))/(er*(1.015f-.265f*sat(dy)));
                    float rr=dx*dx+dy*dy;
                    if(rr>=2.89f)continue;
                    float t=sat(1.f-rr*.345f);
                    m=t*t;
                }else if(capsule){
                    if((a<s.u0&&s.u0>-.999f)||(a>s.u1&&s.u1<.999f)||(b<s.v0&&s.v0>-.999f)||(b>s.v1&&s.v1<.999f))continue;
                    float half=std::max(.112f,(s.n.z>.7f?.257f:.232f)*s.hv);
                    if(s.n.z<.7f && half>.27f)half=std::min(s.hu,half+.126f*(s.hv-1.18f));
                    float tip=std::max(0.f,std::abs(a)*s.hu-std::max(0.f,s.hu-half));
                    float side=b*s.hv;
                    float pin=.055f*std::sin((py+yy)*3.31f+(px+xx)*2.59f);
                    half*=1.f+pin;
                    float d=std::sqrt(side*side+tip*tip);
                    float smooth=sat(.5f+(half-d)/(.155f+.46f*half));
                    m=smooth*smooth*(3.f-2.f*smooth);
                }else if(s.mask==6?((a<s.u0&&s.u0>-.999f)||(a>s.u1&&s.u1<.999f)||
                                  (b<s.v0&&s.v0>-.999f)||(b>s.v1&&s.v1<.999f)):
                                  (a<s.u0||a>s.u1||b<s.v0||b>s.v1))continue;
                else{
                    int tx=std::clamp(int(64*(a+1)),0,127),ty=std::clamp(int(64*(1-b*s.flip)),0,127);
                    m=mask[ty*128+tx]/255.f;
                    if(q>0){
                        float d=std::sqrt(a*a+b*b)/q;
                        float support=sat((1.20f-d)*1.79f);
                        if(s.mask==6){
                            float angle=std::atan2(yy,xx);
                            float a0=s.pos.x*.42f+s.pos.y*.31f+s.pos.z*.27f;
                            float extent=.976f+.071f*std::sin(3*angle+a0)+.061f*std::cos(5*angle-a0)
                                              +.042f*std::sin(11*angle+2*a0)+.029f*std::cos(18*angle-a0);
                            float hang=std::max(0.f,yy/std::max(.03f,size));
                            float rel=std::sqrt(std::max(0.f,d*d-.188f*hang*hang))/std::max(.77f,extent+.092f*m);
                            float absorb=sat((1.17f-rel)*1.24f);
                            m=absorb*(.81f+.19f*m);
                        }else m=std::max(m,support*.93f);
                    }
                }
                if(m<((bead||capsule)?.018f:.13f))continue;
                if(!w){
                    w=wallFor(i,j,s,u,v,d);
                    if(!w){++ws.limited;return hit?serial:0;}
                    w->first=s.now;w->dirty=true;w->settled=false;w->stamp[s.mask>=16]=serial;
                    if(w->until<s.now+s.dry){w->until=s.now+s.dry;w->invDry=1/s.dry;}
                    float roughness=s.projection.map?s.projection.map->rough.at(s.projection.x,s.projection.y):.5f;
                    w->pin=s.pin*(.56f+.88f*roughness);w->rate=s.speed*(1.26f-.52f*roughness)*(s.n.z>.7f?std::sqrt(1.f-s.n.z*s.n.z):1.f);
                    w->left=std::min(w->left,l);w->right=std::max(w->right,r);
                    w->top=std::min(w->top,top);w->bottom=std::max(w->bottom,bot);
                }
                if(s.projection.map){
                    auto& sub=w->substrate[y*N+x];
                    s.projection.sample(a*s.hu,b*s.hv,sub.bed,sub.rough);
                }
                F& b0=w->drops[y*N+x];
                float depth=std::min(s.h*m,std::max(0.f,3.8f-b0.x));
                b0.x+=depth;b0.z=1-(1-b0.z)*(1-m);b0.w+=depth*s.oxygen;
                hit=true;
            }
        }
        if(hit){ws.accepted++;if(s.projection.map)maps.wall++;}
        return hit?serial:0;
    }
    void advanceWall(Wall& w,float now){
        if(!w.stage)allocate(w,true);
        for(const auto& ptr:walls){
            if(!ptr || ptr.get()==&w || !ptr->stage || ptr->bt!=w.bt || ptr->ix!=w.ix || std::abs(ptr->iy-w.iy)!=1)continue;
            const Wall& adj=*ptr;
            if(std::abs(adj.plane-w.plane)>.07f || dot(adj.normal,w.normal)<.999999f)continue;
            bool above=adj.iy<w.iy;
            if((above && w.top>3)||(!above && w.bottom<N-4))continue;
            UINT src=above?N-4:2;
            D3D11_BOX strip{0,src,0,UINT(N),src+2,1};
            const auto& from=adj.layers[adj.last==now?1-adj.side:adj.side][0];
            if(w.dirty && adj.last>w.last && adj.last<now)continue;
            ctx->CopySubresourceRegion(w.layers[w.side][0].t.Get(),0,0,above?0:N-2,0,from.t.Get(),0,&strip);
            ws.edges++;
        }
        Params p{};
        float elapsed=std::max(.001f,now-w.last);
        p.c[0]={std::min(elapsed,.18f),w.dirty?std::min(elapsed,.25f):elapsed,w.pin,w.rate};
        p.c[1].x=2.65f*w.invDry;
        if(now>=w.until)p.c[0].y=10.f/w.invDry;
        ctx->UpdateSubresource(constants.Get(),0,nullptr,&p,0,0);
        ctx->UpdateSubresource(w.force.t.Get(),0,nullptr,w.drops.data(),N*sizeof(F),0);
        if(w.dirty)w.drops.fill({});
        ID3D11ShaderResourceView* srvs[]={w.layers[w.side][0].srv.Get(),w.force.srv.Get()};
        ID3D11UnorderedAccessView* out=w.layers[1-w.side][0].uav.Get();
        ctx->CSSetConstantBuffers(0,1,constants.GetAddressOf());
        ctx->CSSetShader(wallStep.Get(),nullptr,0);
        ctx->CSSetShaderResources(0,2,srvs);
        ctx->CSSetUnorderedAccessViews(0,1,&out,nullptr);
        ctx->Dispatch(N/8,N/8,1);
        srvs[0]=srvs[1]=nullptr;out=nullptr;
        ctx->CSSetShaderResources(0,2,srvs);
        ctx->CSSetUnorderedAccessViews(0,1,&out,nullptr);
        w.side^=1;
        ctx->CopyResource(w.stage.Get(),w.layers[w.side][0].t.Get());
        w.pending=true;w.last=now;w.dirty=false;ws.ticks++;
        w.refresh=now+(now-w.first<1.6f?.105f:std::clamp(.004f/w.invDry,.14f,3.5f));
    }
    void wallMesh(Wall& w,float now){
        vertices.clear();indices.clear();saturation.clear();
        constexpr float threshold=.111f;
        std::array<int,N*N> refs;refs.fill(-1);
        const int yl=std::max(2,w.top-2),yh=std::min(N-3,w.bottom+1);
        const int xl=std::max(2,w.left-2),xh=std::min(N-3,w.right+1);
        for(int y=yl;y<=yh+1;++y)for(int x=xl;x<=xh+1;++x){
            int k=y*N+x;
            float axial=cells[k-N].z+cells[k+N].z+cells[k-1].z+cells[k+1].z;
            float corners=cells[k-N-1].z+cells[k-N+1].z+cells[k+N-1].z+cells[k+N+1].z;
            wallCoverage[k]=.412f*cells[k].z+.110f*axial+.037f*corners;
            if(w.normal.z>.7f)w.runoff[k]=uint8_t(255.f*sat((wallCoverage[k]-threshold)*1.6f)+.5f);
        }
        auto cover=[&](int k){return wallCoverage[k];};
        for(int y=yl-1;y<=yh+2;++y)for(int x=xl-1;x<=xh+2;++x){
            int k=y*N+x;
            const auto& c=cells[k];
            float d=std::max(0.f,c.x+.29f*c.y);
            d=(d*2.7f/(d+2.7f))*std::sqrt(sat(c.z*1.14f));
            wallDepth[k]=d;
            wallSurface[k]=.68f*d+.32f*sat(c.z)+.28f*w.substrate[k].bed/(1+3*d);
        }
        auto depth=[&](int k){return wallDepth[k];};
        auto surface=[&](int k){return wallSurface[k];};
        float life=sat((w.until-now)*w.invDry*4);
        auto emit=[&](int k,int n)->int{
            if(n==k&&refs[k]>=0)return refs[k];
            float f=n==k?0:std::clamp((cover(k)-threshold)/(cover(k)-cover(n)),.002f,.998f);
            float x=float(k%N-2)+f*float(n%N-k%N),y=float(k/N-2)+f*float(n/N-k/N);
            int source=k;
            if(cells[k].x+cells[k].y<.0001f){
                float best=0;
                for(int o:{-1,1,-N,N}){
                    float amount=cells[k+o].x+cells[k+o].y;
                    if(amount>best){source=k+o;best=amount;}
                }
            }
            float wet=life*sat(cells[source].x/std::max(.0001f,cells[source].x+cells[source].y));
            float edge=n==k?sat((cover(k)-threshold)*1.17f):0.f;
            float h=(depth(k)*(1-f)+depth(n)*f)*(.23f+.77f*edge);
            float ax=(surface(k-1)-surface(k+1))*(1-f)+(surface(n-1)-surface(n+1))*f;
            float ay=(surface(k-N)-surface(k+N))*(1-f)+(surface(n-N)-surface(n+N))*f;
            float strength=(w.normal.z>.7f?.055f+.108f*wet:.039f+.122f*wet)/std::sqrt(1.f+ax*ax+ay*ay);
            strength*=.27f+.51f*edge+.26f*wet*edge*(1.f-edge);
            V normal=(w.normal+(w.u*ax+w.v*ay)*strength).unit();
            float sink=1.f-.26f*(w.substrate[k].rough-.5f);
            float ridge=wet*edge*h/(h+.55f);
            float offset=w.normal.z>.7f?.013f+.009f*ridge:.010f+sink*(.001f*edge+.026f*ridge);
            V q=w.base+w.u*(x*Pitch)+w.v*(y*Pitch)+w.normal*offset;
            int i=int(vertices.size());
            if(n==k)refs[k]=i;
            saturation.push_back(wet*edge*sat((h-.16f)*2.0f));
            vertices.emplace_back();
            auto& v=vertices.back();
            v.position[0]=q.x;v.position[1]=q.y;v.position[2]=q.z;
            v.normal[0]=normal.x;v.normal[1]=normal.y;v.normal[2]=normal.z;
            int level=w.bt?7+w.bt:int(.5f+7*sat(cells[source].w));
            float filmU=0;
            if(n==k){
                float contact=std::sqrt(edge*(1.47f-.47f*edge));
                float absorb=h/(h+.46f);
                if(w.normal.z>.7f)filmU=contact*(21.f+28.f*contact+75.f*absorb);
                else filmU=contact*(43.f+17.f*contact+47.f*absorb);
                filmU*=1.f+.17f*(1.f-absorb)*std::clamp(w.substrate[k].bed,-1.f,1.f);
            }
            v.texcoord[0]=(.5f+filmU)/256.f;
            float tint=w.bt==0?std::max(wet,.42f+.18f*wet):wet;
            v.texcoord[1]=(level*64+12.5f+39*tint)/1024.f;v.color=0xffffffff;
            return i;
        };
        auto tri=[&](int a,int b,int c){
            int src[3]={a,b,c},dst[4],count=0;
            for(int j=0;j<3;++j){
                int k=src[j],n=src[(j+1)%3];
                bool in=cover(k)>threshold;
                if(in)dst[count++]=emit(k,k);
                if(in!=(cover(n)>threshold))dst[count++]=in?emit(k,n):emit(n,k);
            }
            for(int j=2;j<count;++j){indices.push_back(dst[0]);indices.push_back(dst[j-1]);indices.push_back(dst[j]);}
        };
        for(int y=yl;y<=yh;++y)
            for(int x=xl;x<=xh;++x){
                int k=y*N+x;
                if(std::max(std::max(cover(k),cover(k+1)),std::max(cover(k+N),cover(k+N+1)))<=threshold)continue;
                if(cover(k)+cover(k+N+1)>cover(k+1)+cover(k+N)){
                    tri(k,k+1,k+N+1);tri(k,k+N+1,k+N);
                }else{tri(k,k+1,k+N);tri(k+1,k+N+1,k+N);}
            }
        if(indices.empty()){discard(w);return;}
        upload(w,w.normal,life,0x4748574100000000ULL|(uint64_t(w.id)<<2));
        ++ws.builds;
    }
    void wallFrameDraw(int fr,float now,V eye,V view){
        if(!ready||!alive()||!wallStep||wallFrame==fr)return;
        wallFrame=fr;
        int reads=0,steps=0,first=cursor;
        for(int j=0;j<WallCap;j++){
            int i=(first+j)%WallCap;
            auto& ptr=walls[i];
            if(!ptr)continue;
            Wall& w=*ptr;
            V rel=w.base+eye*(-1);
            if(dot(rel,rel)>1600*1600||dot(rel,view)<-16||dot(rel,w.normal)>.04f)continue;
            w.seen=now;
            if(w.pending&&reads<4){
                D3D11_MAPPED_SUBRESOURCE map{};
                auto hr=ctx->Map(w.stage.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&map);
                if(hr!=DXGI_ERROR_WAS_STILL_DRAWING){
                    check(hr,"wall transfer");
                    for(int y=0;y<N;y++)memcpy(&cells[y*N],static_cast<const uint8_t*>(map.pData)+map.RowPitch*y,N*sizeof(F));
                    ctx->Unmap(w.stage.Get(),0);
                    w.pending=false;reads++;ws.reads++;
                    wallMesh(w,now);
                    w.settled=now>=w.until&&!w.dirty;
                    if(w.settled)ws.dried++;
                }
            }
            if(!w.pending&&steps<4&&!w.settled&&((w.dirty&&now-w.last>=.046f)||now>=w.refresh||now>=w.until)){
                advanceWall(w,now);steps++;cursor=(i+1)%WallCap;
            }
            if(w.mesh){
                remixapi_InstanceInfo instance{};
                instance.sType=REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;instance.mesh=w.mesh;
                instance.transform.matrix[0][0]=instance.transform.matrix[1][1]=instance.transform.matrix[2][2]=1;
                instance.doubleSided=1; instance.categoryFlags=REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_OPACITY_MICROMAP;
                check(api.DrawInstance(&instance),"Remix wall draw");ws.draws++;
            }
        }
        if(steps)ctx->Flush();
    }

    void start(){
        if(ready)return;
        host=GetModuleHandleW(L"d3d9.dll");
        auto init=host?(PFN_remixapi_InitializeLibrary)GetProcAddress(host,"remixapi_InitializeLibrary"):nullptr;
        if(!init)check(1,"Remix unavailable");
        remixapi_InitializeLibraryInfo info{};
        info.sType=REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
        info.version=REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR,REMIXAPI_VERSION_MINOR,REMIXAPI_VERSION_PATCH);
        check(init(&info,&api),"Remix API");
        if(!api.CreateMesh||!api.DrawInstance||!api.DestroyMesh||!api.CreateMaterial||!api.DestroyMaterial)check(1,"incomplete API");
        HMODULE mod=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
          reinterpret_cast<LPCWSTR>(StepCode),&mod))check(1,"module location");
        wchar_t path[32768];
        DWORD size=GetModuleFileNameW(mod,path,32768);
        if(!size||size==32768)check(1,"module path");
        auto root=fs::path(path).parent_path().parent_path().parent_path().parent_path()/L"rtx-remix"/L"mods"/L"ghm_physblood";
        maps.begin(root.parent_path());
        albedo=(root/L"pool_km.dds").wstring(); rough=(root/L"pool_km_rough.dds").wstring();
        if(!fs::is_regular_file(albedo)||!fs::is_regular_file(rough))check(1,"pool material files");
        D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,&level,1,D3D11_SDK_VERSION,&dev,nullptr,&ctx),"GPU device");
        check(dev->CreateComputeShader(StepCode,sizeof StepCode,nullptr,&step),"fluid shader");
        check(dev->CreateComputeShader(DepositCode,sizeof DepositCode,nullptr,&deposit),"deposit shader");
        if(FAILED(dev->CreateComputeShader(WallCode,sizeof WallCode,nullptr,&wallStep)))ws.errors++;
        D3D11_BUFFER_DESC b{}; b.ByteWidth=sizeof(Params); b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        check(dev->CreateBuffer(&b,nullptr,&constants),"constant buffer");
        D3D11_SAMPLER_DESC samp{};
        samp.AddressU=samp.AddressV=samp.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        samp.MaxLOD=D3D11_FLOAT32_MAX; samp.ComparisonFunc=D3D11_COMPARISON_NEVER;
        samp.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
        check(dev->CreateSamplerState(&samp,&point),"point sampler");
        samp.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        check(dev->CreateSamplerState(&samp,&linear),"linear sampler");
        remixapi_MaterialInfoOpaqueEXT pbr{};
        pbr.sType=REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
        pbr.albedoConstant={1,1,1};pbr.opacityConstant=1;pbr.roughnessConstant=.116f;pbr.roughnessTexture=rough.c_str();
        pbr.alphaTestType=7;
        if(fs::is_regular_file(root/L"film_rough.dds")){
            rough=(root/L"film_rough.dds").wstring();
            pbr.roughnessTexture=rough.c_str();
        }
        pbr.albedoConstant={.74f,.71f,.64f};
        pbr.useDrawCallAlphaState=0;
        pbr.blendType_hasvalue=1;
        pbr.blendType_value=0;
        remixapi_MaterialInfo material{};
        material.sType=REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
        material.pNext=&pbr;material.hash=0x47484D5052580d22ULL;
        bodyColor=(root/L"pool_skin.dds").wstring();
        material.albedoTexture=fs::is_regular_file(bodyColor)?bodyColor.c_str():albedo.c_str();
        material.spriteSheetRow=material.spriteSheetCol=1;
        material.filterMode=2;material.wrapModeU=material.wrapModeV=3;
        check(api.CreateMaterial(&material,&film),"Remix material");
        if(!film)check(1,"material handle");
        pbr.blendType_hasvalue=1;
        wallColor=(root/L"film_wall_color.dds").wstring();
        material.albedoTexture=fs::is_regular_file(wallColor)?wallColor.c_str():albedo.c_str();
        wallRough=(root/L"wall_sheen.dds").wstring();
        if(fs::is_regular_file(root/L"film_wall_rough.dds"))wallRough=(root/L"film_wall_rough.dds").wstring();
        pbr.roughnessTexture=fs::is_regular_file(wallRough)?wallRough.c_str():rough.c_str();
        pbr.roughnessConstant=.144f;
        pbr.albedoConstant={1.f,.98f,.98f};
        material.hash=0x47484D5052580d24ULL;
        if(api.CreateMaterial(&material,&wetWall)!=0)wetWall=nullptr;
        remixapi_MaterialInfoTranslucentEXT wet{};
        wet.sType=REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT;
        wet.refractiveIndex=1.087f;wet.transmittanceColor={1,1,1};
        wet.transmittanceMeasurementDistance=1.f;
        wet.thinWallThickness_hasvalue=1;wet.thinWallThickness_value=.0015f;
        material.pNext=&wet;material.hash=0x47484D5052580c53ULL;
        material.albedoTexture=nullptr;
        if(api.CreateMaterial(&material,&liquid)!=0)liquid=nullptr;
        try{air.init(api,root);}catch(...){air.errors++;}
        ready=true;
        snprintf(status,sizeof status,"Remix %d.%d.%d | D3D11 CS5 | %s",REMIXAPI_VERSION_MAJOR,REMIXAPI_VERSION_MINOR,REMIXAPI_VERSION_PATCH,liquid?"blended+wet":"feathered");
    }
    bool alive()const{return host&&GetModuleHandleW(L"d3d9.dll")==host;}
    void discard(Tile& t){
        if(t.mesh&&alive())api.DestroyMesh(t.mesh);
        t.mesh=nullptr;
    }
    void clear(){
        if(alive()&&api.DestroyMesh)air.clear(api);
        clearWalls();
        for(auto& ptr:tiles)if(ptr){discard(*ptr);ptr.reset();}
        stats.live=0;frame=-1;
    }
    ~Renderer(){
        clear();
        if(air.mist&&alive())api.DestroyMaterial(air.mist);

        if(liquid&&alive())api.DestroyMaterial(liquid);
        if(wetWall&&alive())api.DestroyMaterial(wetWall);
        if(film&&alive())api.DestroyMaterial(film);
        if(ctx){ctx->ClearState();ctx->Flush();}
    }
    void allocate(Tile& t,bool wall=false) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=desc.Height=N;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        for(auto& layer:t.layers)for(auto& x:layer){
            if(wall && &x!=&layer[0])continue;
            check(dev->CreateTexture2D(&desc,nullptr,&x.t),"tile");
            check(dev->CreateShaderResourceView(x.t.Get(),nullptr,&x.srv),"tile read");
            check(dev->CreateUnorderedAccessView(x.t.Get(),nullptr,&x.uav),"tile write");
            const float zero[4]={};
            ctx->ClearUnorderedAccessViewFloat(x.uav.Get(),zero);
        }
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        check(dev->CreateTexture2D(&desc,nullptr,&t.force.t),"force");
        check(dev->CreateShaderResourceView(t.force.t.Get(),nullptr,&t.force.srv),"force view");
        desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        check(dev->CreateTexture2D(&desc,nullptr,&t.stage),"transfer");
    }
    void pass(Tile& t,const Params& params,bool add) {
        auto& src=t.layers[t.side];auto& dst=t.layers[1-t.side];
        ID3D11ShaderResourceView* srvs[]={src[0].srv.Get(),t.force.srv.Get(),src[1].srv.Get(),src[2].srv.Get()};
        ID3D11UnorderedAccessView* uavs[]={dst[0].uav.Get(),dst[1].uav.Get(),dst[2].uav.Get()};
        ctx->UpdateSubresource(constants.Get(),0,nullptr,&params,0,0);
        ctx->CSSetConstantBuffers(0,1,constants.GetAddressOf());
        ctx->CSSetSamplers(0,1,(add?linear:point).GetAddressOf());
        ctx->CSSetShader(add?deposit.Get():step.Get(),nullptr,0);
        ctx->CSSetShaderResources(0,4,srvs);
        ctx->CSSetUnorderedAccessViews(0,3,uavs,nullptr);
        ctx->Dispatch(N/8,N/8,1);
        ID3D11ShaderResourceView* offR[4]={};ID3D11UnorderedAccessView* offW[3]={};
        ctx->CSSetShaderResources(0,4,offR);ctx->CSSetUnorderedAccessViews(0,3,offW,nullptr);
        t.side^=1;
        if(add)stats.adds++;else{stats.dispatch++;t.steps++;}
    }
    void depositField(Tile& t,const Input& s,Params& params) {
        float old=t.scale;
        float reach=std::max(2.f,s.target*1.52f);
        t.scale=std::max(t.scale,2*reach/N);
        bool changed=t.gridVersion!=s.revision;
        if(changed){
            t.grid.reset();
            if(s.grid){
                auto grid=std::make_unique<FloorMap>();
                grid->scale=std::clamp(at(s.grid,28,1),0.f,32.f);
                for(int i=0;i<(grid->scale==0?1:49);i++)grid->cells[i]=projection(s.grid,28,2+i*7);
                t.grid=std::move(grid);
            }
            t.gridVersion=s.revision;
        }
        if(t.scale!=old||changed){
            if(t.grid)maps.floor++;
            for(int y=0;y<N;y++)for(int x=0;x<N;x++){
                float a=(x+.5f-N*.5f)*t.scale,b=(y+.5f-N*.5f)*t.scale;
                float px=s.pos.x+a*s.u.x+b*s.v.x,py=s.pos.y+a*s.u.y+b*s.v.y;
                float pin=1+.22f*std::sin(.83f*px+.6f*py)*std::cos(.4f*px-.82f*py);
                bool edge=x==0||y==0||x==N-1||y==N-1;
                float bed=0;
                if(t.grid){
                    auto& proj=t.grid->find(a,b);
                    if(proj.map){
                        float h,r;proj.sample(a,b,h,r);
                        bed=.24f*h;
                        pin=.56f+.88f*r+.11f*h;
                        if(proj.map->height.w)maps.bedCells++;
                        if(proj.map->rough.w){maps.roughCells++;maps.minR=std::min(maps.minR,r);maps.maxR=std::max(maps.maxR,r);}
                    }
                }
                cells[y*N+x]={bed,0,pin,edge?-1.f:t.scale*1.905f};
            }
            ctx->UpdateSubresource(t.force.t.Get(),0,nullptr,cells.data(),sizeof(F)*N,0);
        }
        float add=std::max(0.f,s.vol-t.vol);
        if(add<=0&&old==t.scale)return;
        float dx=std::clamp(s.dx/t.scale,-22.f,22.f),dy=std::clamp(s.dy/t.scale,-22.f,22.f);
        float mm=t.scale*19.05f;
        float r=std::clamp(std::sqrt(add/(Pi*2.7f))/mm,1.8f,28.f-std::max(std::abs(dx),std::abs(dy)));
        float weight=0;
        for(int y=1;y<N-1;y++)for(int x=1;x<N-1;x++){
            float u=(x+.5f-N*.5f-dx)/r,v=(y+.5f-N*.5f-dy)/r;
            weight+=std::max(0.f,1.f-u*u-v*v);
        }
        params.c[17]={dx+N*.5f,dy+N*.5f,r,add/(std::max(weight,.1f)*mm*mm)};
        params.c[18]={old>0?t.scale/old:1.f,2.4f,s.oxy,0};
        pass(t,params,true);t.vol=s.vol;
    }
    struct Tap{
        int k;
        float a,b;
        Tap()=default;
        Tap(float x,float y){
            x=std::clamp(x+N*.5f-.5f,0.f,float(N-2));
            y=std::clamp(y+N*.5f-.5f,0.f,float(N-2));
            k=int(x)+int(y)*N;
            a=x-int(x);b=y-int(y);
        }
        void momentum(const F* h,float& x,float& y)const{
            h+=k;
            x=((1-a)*h[0].z+a*h[1].z)*(1-b)+((1-a)*h[N].z+a*h[N+1].z)*b;
            y=((1-a)*h[0].w+a*h[1].w)*(1-b)+((1-a)*h[N].w+a*h[N+1].w)*b;
        }
        float read(const float* h,int offset=0)const{
            h+=k+offset;
            return ((1-a)*h[0]+a*h[1])*(1-b)+((1-a)*h[N]+a*h[N+1])*b;
        }
    };
    struct RayTaps{
        float c,s;
        std::array<Tap,28> taps;
    };
    std::array<float,N*N> heightFilm,solid;
    void build(Tile& t,const Input& s) {
        static constexpr int subdivisions=4,rays=Rays*subdivisions,rings=10;
        vertices.resize(1+rings*rays);saturation.resize(vertices.size());
        indices.clear();indices.reserve(rays*(2*rings-1)*3);
        static const auto scan=[](){
            std::array<RayTaps,rays> samples{};
            for(int i=0;i<rays;++i){
                float ang=2*Pi*i/rays;
                auto& e=samples[i];
                e.c=std::cos(ang);e.s=std::sin(ang);
                for(int j=1;j<=28;++j)e.taps[j-1]=Tap(j*e.c,j*e.s);
            }
            return samples;
        }();
        for(int i=0;i<N*N;++i){
            float dry=std::max(0.f,cells[i].y);
            heightFilm[i]=cells[i].x+.32f*dry;
            solid[i]=cells[i].x+dry;
        }
        float pitch=t.scale;
        float phase=s.pos.x*.317f+s.pos.y*.173f+s.pos.z*.067f;
        int level=s.bt?s.bt+7:int(.5f+7*sat(s.oxy));
        const float thicknessLimit=std::clamp(s.target*.092f,.008f,.173f);
        const float limitMM=thicknessLimit*19.05f;
        auto put=[&](int i,float x,float y,float contact,float slope,V outward,float edgeWidth,float junction){
            float roughness=.5f,bed=0;
            if(t.grid){
                auto& proj=t.grid->find(x,y);
                if(proj.map)proj.sample(x,y,bed,roughness);
            }
            float fx=x/pitch,fy=y/pitch;
            Tap t0(fx,fy);
            float a,b;
            if(std::max(std::abs(fx),std::abs(fy))<N*.5f-2.5f){
                a=t0.read(heightFilm.data(),-1)-t0.read(heightFilm.data(),1);
                b=t0.read(heightFilm.data(),-N)-t0.read(heightFilm.data(),N);
            }else{
                a=Tap(fx-1,fy).read(heightFilm.data())-Tap(fx+1,fy).read(heightFilm.data());
                b=Tap(fx,fy-1).read(heightFilm.data())-Tap(fx,fy+1).read(heightFilm.data());
            }
            float total=t0.read(solid.data());
            float depth=t0.read(heightFilm.data());
            float wet=sat((depth-.32f*total)/std::max(.0001f,.68f*total))*s.wet;
            saturation[i]=wet;
            float coverage=sat(contact+contact*(1.f-contact)*(.48f*(roughness-.5f)-.64f*bed));
            float rim=coverage*(1.f-coverage);
            float wetDepth=std::max(0.f,depth-.32f*total)/.68f;
            float compression=limitMM/(limitMM+wetDepth);
            float height=thicknessLimit*(1.f-compression);
            float rounded=coverage*(2.f-coverage);
            float surface=(.0015f+.001f*bed+height*wet)*rounded+.016f*wet*rim;
            float gradScale=(.5f/19.05f)*compression*compression*wet*rounded/std::max(pitch,.015f);
            V grad=(s.u*a+s.v*b)*std::min(.23f,gradScale+.015f*(1.f-wet));
            float mx,my;
            t0.momentum(cells.data(),mx,my);
            float momentum=std::sqrt(mx*mx+my*my);
            float disturbance=wet*rounded*momentum/(momentum+.45f+2.6f*wetDepth);
            V advect=(s.u*mx+s.v*my)*(.038f*disturbance/(momentum+.02f));
            float bend=2.f*(1.f-coverage)*height+.016f*(1.f-2.f*coverage);
            float meniscus=std::clamp(bend/edgeWidth,-.02f,.26f)*sat(16.f*rim)*wet;
            float lip=(meniscus+.105f*rim)*(1.f-.8f*junction);
            V tangent=grad+advect+outward*lip;
            V normal=(s.n+tangent*(1.f/std::sqrt(1.f+3.f*dot(tangent,tangent)))).unit();
            V q=s.pos+s.u*x+s.v*y+s.n*(.0255f+slope+surface);
            auto& v=vertices[i];
            v.position[0]=q.x;v.position[1]=q.y;v.position[2]=q.z;
            v.normal[0]=normal.x;v.normal[1]=normal.y;v.normal[2]=normal.z;
            float opacityU=255.f*std::sqrt(sat(.25f*total));
            float c2=coverage*coverage;
            float optical=42.f*coverage+213.f*c2*(.56f+.44f*c2);
            float outlet=sat(-2.2f*outward.z);
            float index=std::min(optical,std::max((53.f+26.f*outlet)*coverage,opacityU));
            v.texcoord[0]=(.5f+index)/256.f;
            v.texcoord[1]=(level*64+12.5f+39.f*wet)/1024.f;
            v.color=0xffffffff;
        };
        put(0,0,0,1,0,s.u,1,0);
        struct Ray {float c,s,radius,slope,edge;V dir;float junction=0;};
        Ray ray[rays];
        for(int i=0;i<rays;++i){
            float ang=2*Pi*i/rays,c=scan[i].c,sn=scan[i].s;
            int k=i/subdivisions,l=(k+1)%Rays;
            float f=float(i%subdivisions)/subdivisions;
            float extent=s.rr[k]*(1-f)+s.rr[l]*f;
            float slope=s.slope[k]*(1-f)+s.slope[l]*f;
            float noise=.050f*std::sin(3*ang+phase)+.033f*std::sin(5*ang-phase*2)+.022f*std::cos(9*ang+phase);
            float pocket=sat((.38f+std::sin(7*ang-phase)*.51f+std::sin(15*ang+phase)*.36f));
            noise+=.064f*(pocket*pocket-.26f);
            float pin=.037f*std::sin(17*ang-phase)+.026f*std::cos(24*ang+phase*2)+.017f*std::sin(32*ang-phase*3);
            float front=0,prev=0;
            for(int j=1;j<=28;++j){
                float at=j*pitch;
                float depth=scan[i].taps[j-1].read(heightFilm.data());
                if(prev>.08f&&depth<=.08f)front=at-pitch*sat((.08f-depth)/(prev-depth));
                if(depth>.08f)front=at;
                prev=depth;
            }
            V dir=s.u*c+s.v*sn;
            float tilt=sat(2.15f*(1.f-s.n.z*s.n.z));
            float downhill=sat(-dir.z*2.15f);
            float lobe=downhill*downhill; lobe*=lobe; lobe*=lobe;
            float draw=tilt*(.235f*lobe-.057f+.019f*downhill+.022f*dir.z);
            noise*=1.f-.52f*tilt*downhill;
            float radius=extent*std::clamp(.389f+draw+noise+.85f*pin+.195f*front/std::max(.1f,extent),.31f,.77f);
            float roughness=.5f,bed=0;
            if(t.grid){
                float rx=radius*c,ry=radius*sn;
                auto& proj=t.grid->find(rx,ry);
                if(proj.map){
                    proj.sample(rx,ry,bed,roughness);
                    radius=std::min(extent,radius*std::clamp(1.f-.14f*bed+.13f*(.5f-roughness),.88f,1.10f));
                }
            }
            ray[i]={c,sn,radius,slope,.254f+pin+.125f*roughness+.162f*pocket,dir};
        }
        float joins[rays]{},radii[rays];
        if(s.n.z>.7f&&s.n.z<=.967f){
            for(const auto& ptr:walls){
                if(!ptr||!ptr->mesh||ptr->bt!=s.bt||dot(ptr->normal,s.n)<.9999f)continue;
                const Wall& runoff=*ptr;
                V delta=s.pos+runoff.base*(-1);
                if(std::abs(dot(delta,runoff.normal))>.11f)continue;
                float limit=Span+s.target*1.65f;
                if(std::abs(dot(delta,runoff.u))>limit||std::abs(dot(delta,runoff.v))>limit)continue;
                for(int i=0;i<rays;++i){
                    const auto& rr=ray[i];
                    if(rr.dir.z>=-.05f)continue;
                    V rim=s.pos+rr.dir*rr.radius;
                    float step=std::min(.28f,.11f*rr.radius);
                    float overlap=runoff.coverageAt(rim)*.56f
                        +runoff.coverageAt(rim+rr.dir*step)*.28f
                        +runoff.coverageAt(rim+rr.dir*(-step))*.16f;
                    joins[i]=std::max(joins[i],overlap);
                }
            }
        }
        for(int i=0;i<rays;++i){
            float j=.50f*joins[i]+.20f*(joins[(i+rays-1)%rays]+joins[(i+1)%rays])
                   +.05f*(joins[(i+rays-2)%rays]+joins[(i+2)%rays]);
            ray[i].radius+=std::min(.86f,ray[i].radius*.22f)*j;
            ray[i].edge+=j*.137f;ray[i].junction=j;
        }
        for(int i=0;i<rays;++i){
            float mean=.5f*(ray[(i+1)%rays].radius+ray[(i+rays-1)%rays].radius);
            radii[i]=std::min(ray[i].radius*1.14f,.66f*ray[i].radius+.34f*mean);
        }
        for(int i=0;i<rays;++i)ray[i].radius=radii[i];
        for(int i=0;i<rays;++i){
            const auto& rr=ray[i];
            float rate=(ray[(i+1)%rays].radius-ray[(i+rays-1)%rays].radius)*float(rays)/(4*Pi);
            float turn=std::clamp(rate/std::max(.05f,rr.radius),-.92f,.92f);
            V outward=(rr.dir+(s.u*rr.s+s.v*(-rr.c))*turn).unit();
            for(int j=0;j<rings;++j){
                constexpr float radiusAt[]={.17f,.34f,.51f,.66f,.757f,.825f,.883f,.925f,.964f,1.f};
                float rad=radiusAt[j],r=rad*rr.radius;
                auto index=1+i*rings+j,other=1+((i+1)%rays)*rings+j;
                put(index,rr.c*r,rr.s*r,sat((1.f-rad)/rr.edge),rr.slope*r,outward,std::max(.094f,rr.edge*rr.radius),rr.junction);
                if(rad>(s.n.z>.98f?.69f:.76f))saturation[index]=0;
                auto tri=[&](int a,int b,int c){indices.push_back(a);indices.push_back(b);indices.push_back(c);};
                if(!j)tri(0,index,other);
                else {tri(index-1,index,other);tri(index-1,other,other-1);}
            }
        }
        upload(t,s.n,s.wet,0x4748505200000000ULL|(uint64_t(s.id)<<2),s.bt==0);stats.builds++;
    }
    void upload(Tile& t,V normal,float wet,uint64_t key,bool absorbent=false){
        remixapi_MeshInfoSurfaceTriangles surface{};
        surface.vertices_values=vertices.data();surface.vertices_count=vertices.size();
        surface.indices_values=indices.data();surface.indices_count=indices.size();
        surface.material=(wetWall&&(key>>32)==0x47485741ULL)?wetWall:film;
        remixapi_MeshInfoSurfaceTriangles surfaces[2]={surface,surface};
        bool useLayer=!absorbent&&liquid&&wet>.30f&&(key>>32)==0x47485052ULL;
        if(useLayer){
            glaze=vertices;
            coatIndices.clear();coatIndices.reserve(indices.size());
            for(size_t k=0;k<glaze.size();++k){
                auto& v=glaze[k];
                float rise=.0055f+.001f*saturation[k];
                float center=sat((v.texcoord[0]-.13f)*3.2f)*saturation[k];
                float bend=.305f-.218f*center;
                V layer=(V{v.normal[0],v.normal[1],v.normal[2]}*bend+normal*(1.f-bend)).unit();
                v.normal[0]=layer.x;v.normal[1]=layer.y;v.normal[2]=layer.z;
                v.position[0]+=normal.x*rise; v.position[1]+=normal.y*rise; v.position[2]+=normal.z*rise;
            }
            for(size_t k=0;k<indices.size();k+=3){
                auto a=indices[k],b=indices[k+1],c=indices[k+2];
                if(std::min({saturation[a],saturation[b],saturation[c]})<.30f)continue;
                coatIndices.push_back(a);coatIndices.push_back(b);coatIndices.push_back(c);
            }
            useLayer=!coatIndices.empty();
            surfaces[1].indices_values=coatIndices.data();surfaces[1].indices_count=coatIndices.size();
            surfaces[1].material=liquid;surfaces[1].vertices_values=glaze.data();
        }
        remixapi_MeshInfo info{};
        info.sType=REMIXAPI_STRUCT_TYPE_MESH_INFO;
        info.surfaces_values=surfaces;info.surfaces_count=useLayer?2:1;
        info.hash=key|(++t.revision%3);
        remixapi_MeshHandle fresh=nullptr;
        check(api.CreateMesh(&info,&fresh),"Remix CreateMesh");
        if(!fresh)check(1,"empty mesh");
        discard(t);t.mesh=fresh;
    }
    bool poll(Tile& t,const Input& s){
        D3D11_MAPPED_SUBRESOURCE map{};
        auto hr=ctx->Map(t.stage.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&map);
        if(hr==DXGI_ERROR_WAS_STILL_DRAWING){stats.busy++;return false;}
        check(hr,"staging");
        for(int y=0;y<N;y++)memcpy(&cells[y*N],static_cast<const uint8_t*>(map.pData)+map.RowPitch*y,N*sizeof(F));
        ctx->Unmap(t.stage.Get(),0);t.pending=false;stats.reads++;
        float peak=0,mass=0,mom=0;
        for(auto& c:cells){
            if(!std::isfinite(c.x+c.y+c.z+c.w)||c.x>1e5f)check(1,"invalid film");
            peak=std::max(c.x,peak);mass+=c.x+std::max(0.f,c.y);
            mom+=std::abs(c.z)+std::abs(c.w);
        }
        t.peak=peak;t.mass=mass*19.05f*19.05f*t.scale*t.scale;t.flow=mom;
        if(mass>.0001f)build(t,s);
        t.settled=t.mesh&&(s.wet<=0.f||peak<1e-5f)&&t.vol>=s.vol-.05f;
        return true;
    }
    bool submit(Input& s){
        if(!ready||!alive())return false;
        if(frame!=s.frame){
            frame=s.frame;updates=reserved=added=0;stats.frames++;
            for(auto& p:tiles)if(p&&(p->frame+90<frame||p->frame>frame)){
                discard(*p);p.reset();stats.live--;stats.evicted++;
            }
            for(auto& p:tiles)if(p)p->priority=false;
            for(int i=0;i<3;i++){
                Tile* next=nullptr;
                for(auto& p:tiles)if(p&&p->waiting&&!p->priority&&p->frame==frame-1&&
                    (!next||p->waiting<next->waiting))next=p.get();
                if(!next)break;
                next->priority=true;reserved++;
            }
        }
        Tile* tile=nullptr;
        for(auto& p:tiles)if(p&&p->id==s.id){tile=p.get();break;}
        if(!tile && (updates+reserved<3||!added)){
            for(auto& p:tiles)if(!p){
                auto tmp=std::make_unique<Tile>();allocate(*tmp);p=std::move(tmp);tile=p.get();
                added++;tile->id=s.id;tile->last=tile->first=s.time;stats.live++;break;
            }
        }
        if(!tile)return false;
        Tile& t=*tile;
        if(t.frame==frame)return t.mesh!=nullptr;
        t.frame=frame;
        if(t.pending)poll(t,s);
        if(t.priority)reserved--;
        bool due=!t.pending&&(t.gridVersion!=s.revision||(!t.settled&&s.time>=t.refresh)||!t.mesh||s.vol>t.vol+.05f);
        bool budget=t.priority||updates+reserved<3||!t.steps;
        if(!due||budget)t.waiting=0;
        else if(!t.waiting)t.waiting=frame;
        if(due&&budget){
            updates++;
            auto params=s.params;
            auto& c=params.c;
            double dt=std::clamp(double(s.time-t.last),.004,.2);
            int steps=std::clamp(int(std::ceil(dt*45)),1,8);
            c[0]={1.f/N,1.f/N,float(dt/steps),0};
            c[12].x=-1;c[12].y=s.pos.x;c[12].z=s.pos.y;
            c[13]={1,-980*s.u.z,-980*s.v.z,-980*s.n.z};
            c[14]={0,-10000,0,0};c[15]=c[16]={0,1,0,1};
            bool growing=s.vol>t.vol+.05f;
            if(growing||!t.steps||t.gridVersion!=s.revision)depositField(t,s,params);
            for(int i=0;i<steps;i++){
                c[14].x=float(t.steps&1);pass(t,params,false);
            }
            ctx->CopyResource(t.stage.Get(),t.layers[t.side][0].t.Get());
            ctx->Flush();
            t.pending=true;t.last=s.time;
            if(growing){t.first=s.time;t.settled=false;}
            t.refresh=s.time+((s.time-t.first)<3.f?.068f:.18f);
        }
        if(!t.mesh)return false;
        remixapi_InstanceInfo instance{};
        instance.sType=REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;instance.mesh=t.mesh;
        instance.transform.matrix[0][0]=instance.transform.matrix[1][1]=instance.transform.matrix[2][2]=1;
        instance.doubleSided=1; instance.categoryFlags=REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_OPACITY_MICROMAP;
        check(api.DrawInstance(&instance),"Remix DrawInstance");stats.draws++;
        return true;
    }
};
static std::unique_ptr<Renderer> engine;
static char reason[192]="inactive";
static float num(ILua* l,int i){
    double a=l->GetNumber(i);
    if(!std::isfinite(a)||std::abs(a)>1e9)throw 2;
    return float(a);
}
static float at(ILua* l,int i,int j){
    l->PushNumber(j);l->RawGet(i);double a=l->GetNumber(-1);l->Pop();
    if(!std::isfinite(a)||std::abs(a)>1e9)throw 2;
    return float(a);
}
static void fail(){
    if(engine){snprintf(reason,sizeof reason,"%s",engine->status);engine.reset();}
}
LUA_FUNCTION(OpenGpu){
    try{
        if(!engine){
            unsigned len=0;
            const char* data=LUA->Top() && LUA->GetType(1)==Type::String ? LUA->GetString(1,&len) : nullptr;
            if(!data || len!=sizeof(Renderer::alphaMasks)){
                LUA->PushBool(false);
                LUA->PushString("Wall masks missing or incomplete. Update the PHYSblood Workshop addon.");
                return 2;
            }
            engine=std::make_unique<Renderer>();
            std::memcpy(engine->alphaMasks,data,len);
            engine->start();
        }
    }catch(...){fail();}
    LUA->PushBool(engine&&engine->ready);
    LUA->PushString(engine?engine->status:reason);return 2;
}
LUA_FUNCTION(PBRMap){
    int id=0;
    try{
        if(engine&&LUA->Top()&&LUA->GetType(1)==Type::String){
            unsigned len=0;const char* bytes=LUA->GetString(1,&len);
            id=engine->maps.lookup(bytes,len);
        }else if(engine)id=engine->maps.ready()?int(engine->maps.index.size()):-1;
    }catch(...){}
    LUA->PushNumber(id);
    return 1;
}
LUA_FUNCTION(PBRChannel){
    if(!engine||LUA->Top()!=7)return 0;
    try{
        auto map=engine->maps.get(int(num(LUA,1)));
        if(!map)return 0;
        auto& m=map->height;
        float u=num(LUA,2),v=num(LUA,3),tx=num(LUA,4),ty=num(LUA,5),dx=num(LUA,6),dy=num(LUA,7);
        float rough=map->rough.at(u,v);
        float bias=0,g=0;
        if(m.w){
            float step=std::clamp(1.55f/std::max(.01f,std::hypot(tx*m.w,ty*m.h)),.35f,1.12f);
            auto atUV=[&](float side,float dist){return m.at(u+tx*side+dx*dist,v+ty*side+dy*dist);};
            auto lane=[&](float w){return .58f*atUV(w,.32f)+.29f*atUV(w,.8f)+.13f*atUV(w,1.28f);};
            float l=lane(-step),r=lane(step),mid=lane(0.f);
            float rise=atUV(0,.82f)-atUV(0,0);
            float delta=l-r;
            float turn=std::clamp(delta*5.2f,-1.f,1.f)*sat((std::abs(delta)-.016f)*15.f);
            bias=turn*(1.f+.42f*sat(rise*6));
            g=sat((std::min(l,r)-mid-.015f)*7.f);
        }
        ++engine->maps.hits;
        LUA->PushNumber(bias);LUA->PushNumber(g);LUA->PushNumber(rough);LUA->PushBool(m.w!=0);return 4;
    }catch(...){return 0;}
}
LUA_FUNCTION(Submit){
    if(!engine||LUA->Top()<27){LUA->PushBool(false);return 1;}
    for(int i=24;i<=27;i++)if(LUA->GetType(i)!=Type::Table){LUA->PushBool(false);return 1;}
    bool drawn=false;
    try{
        Input s{};
        auto vec=[&](int i){return V{num(LUA,i),num(LUA,i+1),num(LUA,i+2)};};
        s.id=int(num(LUA,1));s.frame=int(num(LUA,2));s.time=num(LUA,3);
        s.pos=vec(4);s.u=vec(7);s.v=vec(10);s.n=vec(13);
        s.vol=num(LUA,16);s.target=num(LUA,17);s.oxy=num(LUA,18);
        s.bt=int(num(LUA,19));s.wet=num(LUA,20);s.dx=num(LUA,21);s.dy=num(LUA,22);
        if(s.id<1||s.frame<0||s.vol<.01f||s.target<.1f||s.target>100||s.bt<0||s.bt>7||s.n.z<.3f)throw 2;
        for(int i=0;i<Rays;i++){
            s.rr[i]=std::clamp(at(LUA,24,i+1),0.f,150.f);
            s.slope[i]=at(LUA,25,i+1)/std::max(.1f,at(LUA,26,i+1));
        }
        int j=1;
        for(int i:{1,2,3,11,12}){
            auto& x=s.params.c[i];
            x={at(LUA,27,j),at(LUA,27,j+1),at(LUA,27,j+2),at(LUA,27,j+3)};j+=4;
        }
        if(LUA->Top()>=29 && LUA->GetType(28)==Type::Table){
            s.grid=LUA;s.revision=int(num(LUA,29));
        }
        drawn=engine->submit(s);
    }catch(int code){
        if(code==1)fail();else engine->stats.failed++;
    }catch(...){fail();}
    LUA->PushBool(drawn);return 1;
}
LUA_FUNCTION(WallStamp){
    unsigned id=0;
    if(engine&&LUA->Top()>=24)try{
        auto vec=[&](int i){return V{num(LUA,i),num(LUA,i+1),num(LUA,i+2)};};
        Mark s{};
        s.pos=vec(1);s.n=vec(4);s.u=vec(7);
        s.hu=num(LUA,10);s.hv=num(LUA,11);s.u0=num(LUA,12);s.u1=num(LUA,13);
        s.v0=num(LUA,14);s.v1=num(LUA,15);s.flip=num(LUA,16)<0?-1.f:1.f;
        s.mask=int(num(LUA,17));s.bt=int(num(LUA,18));s.h=std::clamp(num(LUA,19),.01f,2.f);
        s.oxygen=sat(num(LUA,20));s.now=num(LUA,21);s.dry=std::clamp(num(LUA,22),.25f,90000.f);
        s.pin=std::clamp(num(LUA,23),.012f,.28f);s.speed=std::clamp(num(LUA,24),0.f,24.f);
        if(s.mask<0||s.mask>=52||s.bt<0||s.bt>7||(std::abs(s.n.z)>.66f&&!(s.mask==7&&s.n.z>.70f&&s.n.z<=.966f))||
           std::abs(dot(s.n,s.n)-1)>.001f||std::abs(dot(s.u,s.u)-1)>.001f||std::abs(dot(s.n,s.u))>.001f||
           s.hu<.004f||s.hv<.004f||s.hu>42||s.hv>42||dot(s.pos,s.pos)>1e10f)throw 2;
        if(LUA->Top()>=25&&LUA->GetType(25)==Type::Table)s.projection=engine->projection(LUA,25,1);
        id=engine->mark(s);
    }catch(...){engine->ws.errors++;}
    LUA->PushNumber(id);return 1;
}
LUA_FUNCTION(WallDraw){
    if(engine&&LUA->Top()==8)try{
        engine->wallFrameDraw(int(num(LUA,1)),num(LUA,2),{num(LUA,3),num(LUA,4),num(LUA,5)},
         {num(LUA,6),num(LUA,7),num(LUA,8)});
    }catch(...){engine->ws.errors++;engine->clearWalls();engine->wallStep.Reset();}
    return 0;
}
LUA_FUNCTION(WallClear){
    if(engine)try{
        int id=LUA->Top()?int(num(LUA,1)):0;
        engine->clearWalls(unsigned(std::max(id,0)),LUA->Top()>1 && num(LUA,2)>0?1:0);
    }catch(...){engine->ws.errors++;}
    return 0;
}
LUA_FUNCTION(Reset){
    if(engine)engine->clear();return 0;
}
LUA_FUNCTION(EmitMist){
    bool result=false;
    if(engine&&engine->ready&&LUA->Top()==15&&LUA->GetType(15)==Type::Table)try{
        auto vec=[&](int i){return V{num(LUA,i),num(LUA,i+1),num(LUA,i+2)};};
        auto o=vec(1),d=vec(4);
        int n=std::clamp(int(num(LUA,14)),0,6);
        Spray::Plane planes[6]{};
        for(int i=0;i<n;++i){
            int k=i*4;
            planes[i]={{at(LUA,15,k+1),at(LUA,15,k+2),at(LUA,15,k+3)},at(LUA,15,k+4)};
            if(std::abs(dot(planes[i].n,planes[i].n)-1.f)>.02f)throw 2;
        }
        if(dot(o,o)>1.e10f)throw 2;
        result=engine->air.emit(o,d,num(LUA,7),std::clamp(num(LUA,8),10.f,1800.f),
            std::clamp(num(LUA,9),.09f,1.52f),std::clamp(num(LUA,10),0.f,4.5f),
            std::clamp(int(num(LUA,11)),0,7),std::clamp(num(LUA,12),.3f,2.4f),num(LUA,13)>0,planes,n);
    }catch(...){engine->air.errors++;}
    LUA->PushBool(result);return 1;
}
LUA_FUNCTION(MistDraw){
    if(engine&&engine->ready&&engine->alive()&&LUA->Top()==8)try{
        engine->air.draw(engine->api,engine->film,int(num(LUA,1)),num(LUA,2),{num(LUA,3),num(LUA,4),num(LUA,5)},{num(LUA,6),num(LUA,7),num(LUA,8)});
    }catch(...){engine->air.errors++;engine->air.clear(engine->api);}
    return 0;
}
LUA_FUNCTION(MistClear){
    if(engine&&engine->ready&&engine->alive())engine->air.clear(engine->api);
    return 0;
}
LUA_FUNCTION(Report){
    if(!engine){LUA->PushString(reason);return 1;}
    auto x=engine->snapshot();char buffer[896];
    snprintf(buffer,sizeof buffer,"%s | tiles %d, frames %d, steps %d, deposits %d, reads %d, busy %d, builds %d, draws %d, invalid %d, peak %.4f, volume %.1f, flow %.4f",engine->status,x.live,x.frames,x.dispatch,x.adds,x.reads,x.busy,x.builds,x.draws,x.failed,x.peak,x.mass,x.flow);
    auto& w=engine->ws;size_t len=strlen(buffer);
    snprintf(buffer+len,sizeof(buffer)-len," | walls marks %u steps %u reads %u builds %u draws %u limit %u edges %u reused %u dry %u errors %u",w.accepted,w.ticks,w.reads,w.builds,w.draws,w.limited,w.edges,w.reused,w.dried,w.errors);
    bool wetWallOK=engine->wetWall!=nullptr;auto& p=engine->maps;p.ready();len=strlen(buffer);
    snprintf(buffer+len,sizeof(buffer)-len," | wetWall %d | PBR indexed %zu maps %d samples %u stamps %u grids %u bed %u rough %u range %.3f-%.3f",int(wetWallOK),p.index.size(),p.count,p.hits,p.wall,p.floor,p.bedCells,p.roughCells,p.roughCells?p.minR:0,p.maxR);
    auto& a=engine->air;len=strlen(buffer);
    snprintf(buffer+len,sizeof(buffer)-len," | mist bursts %u droplets %u alive %zu max %u draws %u veil %d capped %u planes %u clipped %u mesh %d errors %u",a.accepted,a.spawned,a.grains.size(),a.high,a.draws,int(a.mist!=nullptr),a.capped,a.planes,a.clipped,int(a.mesh!=nullptr),a.errors);

    LUA->PushString(buffer);return 1;
}
}
GMOD_MODULE_OPEN(){
    LUA->PushSpecial(SPECIAL_GLOB);
    LUA->CreateTable();
    LUA->PushCFunction(OpenGpu);LUA->SetField(-2,"Start");
    LUA->PushCFunction(PBRMap);LUA->SetField(-2,"PBRMap");
    LUA->PushCFunction(PBRChannel);LUA->SetField(-2,"PBRChannel");
    LUA->PushCFunction(Submit);LUA->SetField(-2,"Submit");
    LUA->PushCFunction(Reset);LUA->SetField(-2,"Clear");
    LUA->PushBool(true);LUA->SetField(-2,"SlopeRuns");
    LUA->PushBool(true);LUA->SetField(-2,"FlatFilm");
    LUA->PushCFunction(WallStamp);LUA->SetField(-2,"WallStamp");
    LUA->PushCFunction(WallDraw);LUA->SetField(-2,"WallDraw");
    LUA->PushCFunction(WallClear);LUA->SetField(-2,"WallClear");
    LUA->PushCFunction(EmitMist);LUA->SetField(-2,"EmitMist");
    LUA->PushCFunction(MistDraw);LUA->SetField(-2,"MistDraw");
    LUA->PushCFunction(MistClear);LUA->SetField(-2,"MistClear");
    LUA->PushCFunction(Report);LUA->SetField(-2,"Info");
    LUA->SetField(-2,"ghmpb_remix");
    LUA->Pop();return 0;
}
GMOD_MODULE_CLOSE(){engine.reset();return 0;}
