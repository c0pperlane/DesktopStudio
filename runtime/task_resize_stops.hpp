#pragma once

// Resolve a cell boundary through the same monitor-pixel rounding and Melt
// shoulder used to draw the grid. Layout files store whole DIPs.
struct TaskResizeGeometry
{
    double scale;
    float radius;
    bool melt, vertical, wrap, pack;

    TaskResizeGeometry(const Profile &p,const Widget &w,unsigned dpi)
        : scale(dpi/96.), radius(float(barRadius(p,w))), melt(meltItem(p,w)),
          vertical(verticalDock(p,w.surface)), wrap(edgeWidget(w)?w.fitHeight || w.heightPercent:w.freeFitHeight || w.freeHeightPercent),
          pack(melt && vertical && !wrap) {}

    float body(int length,int depth,bool x) const
    {
        float along=float(std::round(length*scale)/scale);
        float cross=float(std::round(depth*scale)/scale);
        return melt && x!=vertical ? along-2*meltShoulder(along,cross,radius) : along;
    }
    int outer(int cells,int cross,bool x) const
    {
        int size=cells;
        if(melt && x!=vertical)
            size+=meltLengthPadding(float(cells),float(std::round(cross*scale)/scale),radius);
        if(body(size,cross,x)+.001f<cells)++size;
        return size;
    }
};

inline std::vector<int> taskResizeWidthStops(const Profile &p,const Widget &w,int height,unsigned dpi,int groups)
{
    std::vector<int> stops;
    if(w.type!="tasks" || groups<1)return stops;
    TaskResizeGeometry g(p,w,dpi);
    int cell=taskCellWidth(w,g.wrap || g.pack);
    for(int i=1;i<=std::min(groups,8192/cell);++i)
        stops.push_back(g.outer(i*cell,height,true));
    return stops;
}

inline std::vector<int> taskResizeHeightStops(const Profile &p,const Widget &w,int width,unsigned dpi,int groups)
{
    std::vector<int> stops;
    if(w.type!="tasks" || groups<1)return stops;
    TaskResizeGeometry g(p,w,dpi);
    int cell=taskCellHeight(w);
    if(g.pack && w.taskButtonStyle=="icon")cell=std::min(cell,w.taskIconSize+10+taskMarkerLane(w));
    for(int i=1;i<=std::min(groups,4320/cell);++i){
        int height=g.outer(i*cell,width,false);
        auto grid=widgetTaskGrid(p,w,groups,g.body(width,height,true),g.body(height,width,false));
        if(grid.rows<i)break;
        stops.push_back(height);
    }
    return stops;
}
