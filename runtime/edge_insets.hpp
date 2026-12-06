#pragma once

inline float meltShoulder(float length,float depth,float corner,float unit=1)
{
    return std::min({10*unit,corner,length/8,depth/4});
}

inline float backingShoulder(float length,float depth,float corner,float unit)
{
    return std::min({12*unit,corner,length/6,depth/3});
}
inline float exposedCornerRadius(float length,float depth,float corner,float shoulder)
{
    return std::min({corner,(length-2*shoulder)/2,depth-shoulder});
}
inline float edgeEndInset(float inward,float depth,float shoulder,float radius)
{
    if(inward<shoulder)return std::sqrt(std::max(0.f,inward*(2*shoulder-inward)));
    if(inward<=depth-radius)return shoulder;
    float dy=inward-depth+radius;
    return shoulder+radius-std::sqrt(std::max(0.f,radius*radius-dy*dy));
}
