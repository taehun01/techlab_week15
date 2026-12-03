// Uses the engine's Detour library and identical query limits against the actual scene bake.
#include "DetourNavMesh.h"
#include "DetourNavMeshQuery.h"
#include <fstream>
#include <vector>
#include <iostream>
#include <cmath>
int main(int argc,char** argv) {
    if(argc!=3)return 2;
    std::ifstream tileFile(argv[1],std::ios::binary);
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(tileFile)),{});
    if(bytes.empty())return 2;
    dtNavMesh mesh;
    if(dtStatusFailed(mesh.init(bytes.data(),int(bytes.size()),0)))return 2;
    dtNavMeshQuery query;
    if(dtStatusFailed(query.init(&mesh,2048)))return 2;
    dtQueryFilter filter;filter.setIncludeFlags(1);
    std::ifstream fixtures(argv[2]);float x,y,gx,gy;int count=0,failed=0;
    while(fixtures>>x>>y>>gx>>gy) {
        float start[]={x,-8,y},goal[]={gx,-8,gy},extent[]={750,100,750},goalExtent[]={1000,600,1000},s[3]{},g[3]{};
        dtPolyRef sr=0,gr=0;
        query.findNearestPoly(start,extent,&filter,&sr,s);
        query.findNearestPoly(goal,goalExtent,&filter,&gr,g);
        dtPolyRef corridor[512];int n=0;
        if(sr&&gr)query.findPath(sr,gr,s,g,&filter,corridor,&n,512);
        float points[512*3];int p=0;
        if(n)query.findStraightPath(s,g,corridor,n,points,nullptr,nullptr,&p,512);
        bool ok=sr&&gr&&n>0&&corridor[n-1]==gr&&p>1
            &&std::hypot(s[0]-x,s[2]-y)<=220&&std::hypot(g[0]-gx,g[2]-gy)<=220;
        ++count;
        if(!ok){++failed;std::cerr<<"FAIL segment "<<count<<" from "<<x<<","<<y<<" to "<<gx<<","<<gy<<" complete="<<(n&&corridor[n-1]==gr)<<"\n";}
    }
    std::cout<<"Lane navigation: "<<(count-failed)<<" / "<<count<<" full paths passed\n";
    return failed||count<32;
}
