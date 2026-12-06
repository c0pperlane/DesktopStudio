#pragma once

template<class Report> void checkMediaAndChartContent(const std::wstring &dir, Report add)
{
    auto doc=json::parse(R"({"version":1,"widgets":[{"id":"sample","surface":"desktop","type":"nowPlaying"}]})");
    auto &record=doc["widgets"].array[0];
    auto widget=[&](){return profileFrom(json::dump(doc)).widgets.front();};
    auto oldMedia=helpers.mediaState;
    auto oldHistory=sensors.history;
    auto oldGpu=sensors.gpu;
    auto oldBands=bands;
    auto oldCpu=sensors.cpu;
    helpers.mediaState=json::parse(R"({"title":"Late bus","artist":"June","album":"Night shift","lyricMode":"synced","previous":"One stop left","current":"Still on the way","next":"Nearly there"})");
    auto original=widget();
    record["mediaSubtitle"]="artist-album";record["mediaCompactSubtitle"]=true;
    auto media=widget();
    add("mediaPerWidgetMetadata",content(original).sub==L"June" && content(media).sub==L"June · Night shift" &&
        compactValue(original,content(original))==L"Late bus" &&
        compactValue(media,content(media))==L"Late bus · June · Night shift");
    helpers.mediaState["album"]="June";
    bool duplicate=content(media).sub==L"June";
    helpers.mediaState["album"]="";helpers.mediaState["artist"]="";helpers.mediaState["title"]="";
    add("mediaMissingMetadata",duplicate && compactValue(media,content(media))==L"No active track");
    const auto beforeStates=helpers.mediaState;
    Widget waitingLyrics;
    waitingLyrics.type="lyrics";
    helpers.mediaState["lyricMode"]="waiting";
    helpers.mediaState["lyricStatus"]="Waiting for a track";
    bool states=true;
    for(const auto &test:std::vector<std::pair<std::string,std::wstring>>{
            {"connecting",L"Connecting to player…"},{"reading",L"Reading track…"},
            {"empty",L"No active track"},{"unavailable",L"Selected player is unavailable"}})
    {
        helpers.mediaState["trackState"]=test.first;
        helpers.mediaState["status"]=test.first=="unavailable"?"Selected player is unavailable":"";
        states &= content(media).main==test.second && content(waitingLyrics).main==test.second;
    }
    helpers.mediaState["title"]="Paused fixture";
    helpers.mediaState["trackState"]="ready";
    helpers.mediaState["playing"]=false;
    add("mediaDetectionStates",states && content(media).main==L"Paused fixture" && content(media).label==L"Paused");
    // The writer's final rename may be followed by a transient sharing violation.
    // Exercise the normal WM_TIMER retry without a second write or change notification.
    auto tile=std::make_unique<Tile>();
    tile->w=original;tile->visible=true;tiles.push_back(std::move(tile));
    const auto statePath=join(helpers.mediaDir,L"state.json");
    helpers.mediaState=json::parse(R"({"status":"Connecting"})");
    bool stored=writeAtomic(statePath,R"({"title":"Recovered track","status":"Connected","trackState":"ready","playing":true})");
    HANDLE lock=CreateFileW(statePath.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
    refreshMediaState();
    bool scheduled=timers[TimerMediaRead] && helpers.mediaState.get("title").str().empty();
    for (int attempt=0; attempt<8; ++attempt)
        controlProc(control,WM_TIMER,TimerMediaRead,0);
    scheduled &= timers[TimerMediaRead];
    if(lock!=INVALID_HANDLE_VALUE)CloseHandle(lock);
    controlProc(control,WM_TIMER,TimerMediaRead,0);
    add("mediaSnapshotRecoversAfterUnlock",stored && lock!=INVALID_HANDLE_VALUE && scheduled &&
        !timers[TimerMediaRead] && content(media).main==L"Recovered track");
    tiles.back()->visible=false;
    writeAtomic(statePath,R"({"title":"Track while covered","status":"Connected","playing":true})");
    refreshMediaState();
    bool slept=!timers[TimerMediaRead] && content(media).main==L"Recovered track";
    tiles.back()->visible=true;
    refreshMediaState();
    add("mediaSnapshotCatchesUpOnExposure",slept && content(media).main==L"Track while covered");
    Helpers resumed;
    auto ready=json::parse(R"({"title":"Cached","artist":"People","source":"player","lyricMode":"synced","current":"Still here"})");
    resumed.acceptMediaSnapshot(ready);
    resumed.acceptMediaSnapshot(json::parse(R"({"status":"Off"})"));
    resumed.acceptMediaSnapshot(json::parse(R"({"trackState":"reading","title":""})"));
    bool held=resumed.mediaState.get("current").str()=="Still here";
    auto search=ready;search["current"]="";search["lyricMode"]="searching";
    resumed.acceptMediaSnapshot(search);
    held &= resumed.mediaState.get("current").str()=="Still here";
    search["title"]="Another recording";resumed.acceptMediaSnapshot(search);
    held &= resumed.mediaState.get("current").str().empty() && resumed.mediaState.get("title").str()=="Another recording";
    resumed.acceptMediaSnapshot(json::parse(R"({"trackState":"empty","title":""})"));
    add("mediaRetainsVerifiedStateOnlyThroughRefresh",held && resumed.mediaState.get("title").str().empty());
    tiles.pop_back();
    helpers.mediaState=beforeStates;
    helpers.mediaState["title"]="Late bus";helpers.mediaState["artist"]="June";helpers.mediaState["album"]="Night shift";
    IWICImagingFactory *factory=nullptr;
    CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
    auto image=[&](const wchar_t *name=nullptr){
        std::vector<DWORD> pixels;Tile t;t.w=widget();t.screen=0;
        int height=t.w.type=="lyrics"?240:190;
        t.rect={0,0,290,height};
        if(factory && EdgeChecks::raster(factory,t,96,290,height,pixels) && name)
            EdgeChecks::writeSample(join(dir,name),pixels,290,height);
        return pixels;
    };
    auto cover=image();
    record["mediaArtwork"]=false;
    auto noCover=image(L"media-no-art.bmp");
    add("mediaArtworkReclaimsSpace",!cover.empty() && cover!=noCover);
    {
        Tile card;card.w=original;card.rect={0,0,360,220};
        std::vector<DWORD> idle,highlight;
        auto renderPlayer=[&](std::vector<DWORD> &pixels){
            Tile frame;frame.w=card.w;frame.rect=card.rect;frame.playbackPointer=card.playbackPointer;
            if(!EdgeChecks::raster(factory,frame,96,360,220,pixels))pixels.clear();
            card.playbackButtons=frame.playbackButtons;
        };
        renderPlayer(idle);
        bool buttons=!idle.empty() && !IsRectEmpty(&card.playbackButtons[2]);
        for(int i=0;i<3 && buttons;++i){
            const RECT hit=card.playbackButtons[i];
            card.playbackPointer={(hit.left+hit.right)/2,(hit.top+hit.bottom)/2};
            card.pressedPlaybackButton=i;
            const char *action=card.playbackAction(card.playbackPointer);
            buttons &= action && std::string(action)==(i==0?"previous":i==1?"playpause":"next");
            buttons &= !card.playbackAction({hit.right+1,hit.top});
            renderPlayer(highlight);
            buttons &= idle.size()==highlight.size() && idle!=highlight;
            for(size_t j=0;j<highlight.size() && buttons;++j)if(idle[j]!=highlight[j]){
                POINT changed{LONG(j%360),LONG(j/360)};buttons &= PtInRect(&hit,changed)!=FALSE;
            }
        }
        add("playbackButtonsHoverAndActIndividually",buttons);
        card.w.mediaControls=false;card.pressedPlaybackButton=-1;
        renderPlayer(highlight);
        add("mediaCardCanHidePlaybackButtons",IsRectEmpty(&card.playbackButtons[0]) &&
            std::string(card.playbackAction({0,0}))=="playpause");
        unsigned sleeveColor=blend(tileTheme(card.w).panel,tileTheme(card.w).accent,.18f);
        int broad=0;
        for(int y=60;y<180;++y)for(int x=108;x<140;++x){
            if(highlight.size()==360*220 && (highlight[y*360+x]&0xffffff)==sleeveColor)++broad;
        }
        add("largeMediaCardsExpandCoverBeyond76Dip",broad>600);
    }
    record["type"]="lyrics";record["lyricContext"]="both";
    auto expanded=image();
    record["lyricContext"]="current-next";auto next=image();
    record["lyricContext"]="current";auto currentOnly=image(L"lyrics-current-only.bmp");
    helpers.mediaState["previous"]="A very different preceding line";helpers.mediaState["next"]="A different following line";
    auto lyric=widget();helpers.mediaState["lyricGap"]="";
    bool solo=content(lyric).sub.empty() && image()==currentOnly;
    add("lyricPerWidgetContext",!currentOnly.empty() && expanded!=next && next!=currentOnly && solo);
    record["lyricContext"]="current-next";
    helpers.mediaState["nextLines"]=json::parse(R"(["One","Two","Three","Four","Five","Six","Seven","Eight","Nine"])");
    auto lyricRaster=[&](int height){
        Tile view;view.w=widget();std::vector<DWORD> pixels;view.rect={0,0,290,height};
        EdgeChecks::raster(factory,view,96,290,height,pixels);return pixels;
    };
    auto small=lyricRaster(125),large=lyricRaster(450);
    helpers.mediaState["nextLines"].array[7]="An eighth visible line";
    add("lyricContextFitsViewport",!small.empty() && !large.empty() && small==lyricRaster(125) && large!=lyricRaster(450));
    record["lyricContext"]="both";
    helpers.mediaState["nextLines"]=json::parse(R"(["Last line"])");
    helpers.mediaState["previousLines"]=json::parse(R"(["One","Two","Three","Four","Five","Six","Seven","Eight","Nine","Ten","Eleven","Twelve"])");
    auto nearEnd=lyricRaster(450);
    helpers.mediaState["previousLines"].array[9]="A changed tenth prior line";
    add("lyricContextBackfillsNearEnd",!nearEnd.empty() && nearEnd!=lyricRaster(450));
    auto cue=json::parse(R"({"title":"Example","artist":"Author","lyricMode":"synced","cueIndex":1,"current":"One"})");
    LyricMotion motion;
    bool transitions=!motion.observe(cue,true,100);
    cue["cueIndex"]=2;cue["current"]="Two";
    transitions &= motion.observe(cue,true,200) && motion.departing==L"One" && motion.remaining(240)>0 &&
                   motion.remaining(200+LyricMotion::duration+1)==0 && !motion.observe(cue,true,245);
    motion.observe(cue,false,246);
    add("pauseOrReducedMotionSettlesCurrentCue",!motion.start && motion.departing.empty() && !motion.remaining(247));
    cue["cueIndex"]=3;cue["current"]="Three";transitions &= !motion.observe(cue,false,420) && !motion.start;
    cue["title"]="Replacement";cue["cueIndex"]=4;cue["current"]="Four";
    transitions &= !motion.observe(cue,true,500);
    cue["cueIndex"]=10;cue["current"]="Ten";
    // Skipping ahead several lines glides (as a jump) rather than snapping; the next line slides.
    transitions &= motion.observe(cue,true,700) && motion.jump==1;
    {
        auto following=cue;following["cueIndex"]=11;following["current"]="Eleven";
        LyricMotion copy=motion;
        add("lyricAnimationOnVisibleCuesSlidesOrGlides",transitions && copy.observe(following,true,1100) && copy.jump==0);
    }
    cue["cueIndex"]=11;
    add("repeatedLyricOnNewCueStillAdvancesOneRow",motion.observe(cue,true,750) && motion.departing==L"Ten");
    add("duplicateLyricPublicationKeepsSameFrame",!motion.observe(cue,true,760) && motion.start==750);
    auto stripFrame=[&](ULONGLONG time){
        Tile strip;strip.w=lyric;strip.w.surface="top";strip.rect={0,0,288,36};
        strip.lyricMotion.departing=L"Outgoing recording line";strip.lyricMotion.start=1000;
        std::vector<DWORD> pixels;
        EdgeChecks::raster(factory,strip,96,288,36,pixels,time);return pixels;
    };
    const auto resting=stripFrame(1210),moving=stripFrame(1050);
    bool clipped=!resting.empty() && resting.size()==moving.size() && resting!=moving;
    if(clipped)for(size_t i=0;i<moving.size();++i)if(i/288<7 || i/288>=29 || i%288<24)
        clipped &= resting[i]==moving[i];
    add("compactLyricMotionClipsInsideTextRow",clipped);
    LyricReadingScroll manual;manual.start=1000;manual.from=0;
    const float midway=manual.at(42,1050);
    manual.from=midway;manual.start=1050;
    add("manualLyricScrollRetargetsAndSettles",midway>0 && midway<42 &&
        std::abs(manual.at(84,1050)-midway)<.001f && manual.at(84,1100)>midway &&
        manual.at(84,1050+LyricReadingScroll::duration)==84 && !manual.active(1050+LyricReadingScroll::duration));
    // A seek backwards glides in from above instead of snapping to the new line.
    {
        Value state;state.kind=Value::Object;
        state.object["lyricMode"].kind=Value::String;state.object["lyricMode"].string="synced";
        auto set=[&](const char *key,const std::string &text){auto &v=state.object[key];v.kind=Value::String;v.string=text;};
        auto cue=[&](int i){auto &v=state.object["cueIndex"];v.kind=Value::Number;v.number=i;};
        set("title","Song");set("current","Line nine");cue(9);
        LyricMotion seek;seek.observe(state,true,1000);
        set("current","Line two");cue(2);
        const bool moved=seek.observe(state,true,2000);
        add("lyricSeekBackGlides",moved && seek.jump==-1 && seek.departing==L"Line nine" && seek.remaining(2100)>0);
    }
    sensors.cpu=42;sensors.history={10,32,86,37,62,42};record["type"]="cpu";
    record["cpuChart"]="history";auto history=image();
    record["cpuChart"]="meter";auto meter=image();
    record["cpuChart"]="none";auto noChart=image();
    add("cpuChartPresentation",!history.empty() && history!=meter && history!=noChart && meter!=noChart);
    sensors.gpu={{L"Example GPU",L"1",20,1024*1024,4*1024*1024}};record["type"]="gpu";
    record["gpuShowMemory"]=true;auto memory=image();
    record["gpuShowMemory"]=false;
    add("gpuMemoryVisibility",!memory.empty() && memory!=image() && content(widget()).sub.empty());
    record["type"]="visualizer";
    for(size_t n=0;n<bands.size();++n)bands[n]=BYTE(40+(n*37)%192);
    record["visualizerBands"]=8;auto eight=image(L"spectrum-eight.bmp");
    record["visualizerBands"]=16;auto sixteen=image();
    record["visualizerBands"]=32;
    add("spectrumBandDensity",!eight.empty() && eight!=sixteen && sixteen!=image());
    record["visualizerBands"]=10;bool rejected=false;
    try{widget();}catch(const std::runtime_error&){rejected=true;}
    add("spectrumDensityValidation",rejected);
    Tile player;player.w=original;player.w.surface="desktop";player.visible=true;
    int width=scaled(300,monitors.front().dpi),height=scaled(150,monitors.front().dpi);
    player.rect={0,0,width,height};
    bool demand=needsAlbumArtwork(player);
    player.w.mediaArtwork=false;demand&=!needsAlbumArtwork(player);
    player.w.mediaArtwork=true;player.visible=false;demand&=!needsAlbumArtwork(player);
    player.visible=true;player.rect.bottom=scaled(36,monitors.front().dpi);
    Widget graphics;graphics.type="gpu";
    auto graphicsSensors=[&](int h){return readoutSensors(graphics,resizeCardBody(current,graphics,220,h,96),1);};
    bool needsMemory=graphicsSensors(140).count("vram") && !graphicsSensors(36).count("vram");
    graphics.gpuShowMemory=false;
    add("widgetContentProviderDemand",demand && !needsAlbumArtwork(player) && needsMemory && !graphicsSensors(140).count("vram"));
    {
        // Paused at fixed positions so the reading clock does not advance.
        Widget lyric;lyric.type="lyrics";
        const std::wstring line=L"One line";
        auto at=[&](double position,const char *marks){
            helpers.mediaState=json::parse(std::string(R"({"lyricMode":"synced","playing":false,"current":"One line","cueStart":2.1,"cueEnd":4,"offsetMs":0,"position":)")+
                std::to_string(position)+R"(,"cueMarks":)"+marks+"}");
            return lyricSungCharacters(lyric,line);
        };
        bool words=at(2.0,"[0,2.1,4,2.5]")==0 && std::abs(at(2.3,"[0,2.1,4,2.5]")-2)<.01 &&
                   std::abs(at(2.5,"[0,2.1,4,2.5]")-4)<.01 && at(9,"[0,2.1,4,2.5]")==float(line.size());
        bool paced=at(2.1,"[]")==0 && at(3,"[]")>0 && at(3,"[]")<float(line.size()) && at(4,"[]")==float(line.size());
        lyric.lyricWords=false;
        bool optional=at(3,"[]")<0;
        add("lyricWordsFollowStampsOrPace",words && paced && optional);
    }
    release(factory);
    helpers.mediaState=std::move(oldMedia);sensors.history=std::move(oldHistory);
    sensors.gpu=std::move(oldGpu);sensors.cpu=oldCpu;bands=oldBands;
}
