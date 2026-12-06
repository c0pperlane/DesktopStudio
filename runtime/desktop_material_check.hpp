#pragma once

inline bool checkWallpaperGeometry()
{
    using namespace DesktopMaterial;
    View view{{-200,0,0,100},{-200,0,200,100},96};
    Picture pic{{2,2,{0xff000000,0xffffffff,0xff000000,0xffffffff}},100,100};
    Placement center(view,pic,DWPOS_CENTER),fit(view,pic,DWPOS_FIT),fill(view,pic,DWPOS_FILL),
              stretch(view,pic,DWPOS_STRETCH),tile(view,pic,DWPOS_TILE),span(view,pic,DWPOS_SPAN);
    if(center.x!=-150 || center.at(pic.reduced,-195,10,0xffaa0000)!=0xffaa0000 ||
       fit.w!=100 || fill.h!=200 || fill.y!=-50 || stretch.w!=200 || stretch.h!=100 ||
       span.x!=-200 || span.w!=400 || span.y!=-150 ||
       tile.at(pic.reduced,-125,37,0)!=0xffffffff || tile.at(pic.reduced,-25,37,0)!=0xffffffff)return false;
    Image stripes;stripes.width=36;stripes.height=9;stripes.pixels.resize(324);
    for(UINT y=0;y<stripes.height;++y)for(UINT x=0;x<stripes.width;++x)
        stripes.pixels[y*36+x]=x<8?0xff000000:x>26?0xffffffff:(x%2?0xffffffff:0xff000000);
    smooth(stripes);
    auto v=[&](UINT x){return int(stripes.pixels[4*36+x]&255);};
    return v(0)==0 && v(35)==255 && v(17)>115 && v(17)<140 && std::abs(v(17)-v(18))<=3;
}
