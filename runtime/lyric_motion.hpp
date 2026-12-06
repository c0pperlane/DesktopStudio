#pragma once
#include <chrono>

// The tick count only advances every ~15.6 ms; motion is timed with the precise clock instead.
inline double motionClockMs(){return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();}

struct LyricMotion
{
    std::string recording,line;
    std::wstring departing;
    int index=-1;
    // 0 = the next line slid in; 1 / -1 = a jump forward or back (a seek or skipped lines),
    // which glides the whole block from that direction instead of snapping.
    int jump=0;
    ULONGLONG start=0;
    double startPrecise=0;
    static constexpr unsigned duration=320;

    bool observe(const Value &m,bool animate,ULONGLONG now)
    {
        if(m.get("lyricMode").str()!="synced"){*this={};return false;}
        std::string key;
        for(auto field:{"source","artist","title","album","recordingLength"}){
            key+=m.get(field).str();key+='\0';
        }
        const auto incoming=m.get("current").str();
        const int next=m.get("cueIndex").integer(-1);
        if(!animate){start=0;departing.clear();}
        if(key==recording && next==index && incoming==line)return false;
        const bool adjacent=next>=0 && index>=0 ? next==index+1 : m.get("previous").str()==line;
        const bool moving=animate && key==recording && !incoming.empty() && !line.empty();
        const bool slide=moving && adjacent;
        const bool leap=moving && !adjacent;
        jump=leap?(next>=0 && index>=0 && next<index?-1:1):0;
        departing=moving?wide(line):L"";
        start=moving?now:0;
        startPrecise=moving?motionClockMs():0;
        recording=std::move(key);line=incoming;index=next;
        return moving;
    }
    // 1 → 0 over the transition with a smooth ease-in-out, so lines neither snap nor overshoot.
    float remaining(ULONGLONG now) const
    {
        if(!start)return 0;
        // Live frames pass the current tick count; then the precise clock times the motion.
        // Any other timestamp (self-tests replaying a timeline) is used as given.
        const ULONGLONG live=GetTickCount64();
        const bool current=startPrecise>0 && now+1000>=live && now<=live+1000;
        const double elapsed=current?motionClockMs()-startPrecise:double(now-start);
        if(elapsed>=duration)return 0;
        const float t=float(std::max(0.,elapsed)/duration);
        const float eased=t<.5f?4*t*t*t:1-std::pow(-2*t+2,3.f)/2;
        return 1-eased;
    }
};

struct LyricReadingScroll
{
    static constexpr unsigned duration=240;
    ULONGLONG start=0;
    double startPrecise=0;
    float from=0;
    void begin(float position,ULONGLONG now){from=position;start=now;startPrecise=now?motionClockMs():0;}
    // Live frames are timed with the precise clock (the tick count moves in ~16 ms steps, which
    // made each wheel notch visibly hop); replayed timestamps in self-tests are used as given.
    double elapsed(ULONGLONG now) const
    {
        const ULONGLONG live=GetTickCount64();
        if(startPrecise>0 && now+1000>=live && now<=live+1000)return motionClockMs()-startPrecise;
        return double(now-start);
    }
    bool active(ULONGLONG now) const{return start && elapsed(now)<duration;}
    float at(float target,ULONGLONG now) const
    {
        if(!active(now))return target;
        float left=1.f-float(std::max(0.,elapsed(now))/duration);
        return target+(from-target)*left*left*left;
    }
};

struct LyricLayouts
{
    std::wstring family;
    float width=0;
    bool centered=false;
    struct Row{IDWriteTextLayout *layout=nullptr;float height=0;};
    std::map<std::pair<std::wstring,float>,Row> rows;
    void clear(){for(auto &entry:rows)release(entry.second.layout);rows.clear();}
    ~LyricLayouts(){clear();}
};
