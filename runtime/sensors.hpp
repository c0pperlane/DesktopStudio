#pragma once
#include "platform.hpp"
struct PdhQuery
{
    PDH_HQUERY q = nullptr;
    std::map<std::wstring, PDH_HCOUNTER> counters;
    ~PdhQuery()
    {
        close();
    }
    void close()
    {
        if (q)
            PdhCloseQuery(q);
        q = nullptr;
        counters.clear();
    }
    void add(const std::wstring &path)
    {
        if (!q && PdhOpenQueryW(nullptr, 0, &q) != ERROR_SUCCESS)
            return;
        PDH_HCOUNTER c = nullptr;
        if (PdhAddEnglishCounterW(q, path.c_str(), 0, &c) == ERROR_SUCCESS)
            counters[path] = c;
    }
    void sample()
    {
        if (q)
            PdhCollectQueryData(q);
    }
    std::vector<std::pair<std::wstring, double>> array(const std::wstring &path) const
    {
        std::vector<std::pair<std::wstring, double>> out;
        auto it = counters.find(path);
        if (it == counters.end())
            return out;
        DWORD bytes = 0, count = 0;
        auto rc = PdhGetFormattedCounterArrayW(it->second, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count,
                                               nullptr);
        if (rc != PDH_MORE_DATA || bytes > 32 * 1024 * 1024)
            return out;
        std::vector<unsigned char> buffer(bytes);
        auto data = (PPDH_FMT_COUNTERVALUE_ITEM_W)buffer.data();
        if (PdhGetFormattedCounterArrayW(it->second, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count,
                                         data) != ERROR_SUCCESS)
            return out;
        for (DWORD i = 0; i < count; i++)
            if (data[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA ||
                data[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
                out.emplace_back(data[i].szName, data[i].FmtValue.doubleValue);
        return out;
    }
    double single(const std::wstring &path) const
    {
        auto it = counters.find(path);
        PDH_FMT_COUNTERVALUE n{};
        if (it != counters.end() &&
            PdhGetFormattedCounterValue(it->second, PDH_FMT_DOUBLE, nullptr, &n) == ERROR_SUCCESS &&
            n.CStatus <= 1)
            return n.doubleValue;
        return NAN;
    }
};
struct Gpu
{
    std::wstring name, luid;
    double load = NAN, used = NAN, total = NAN;
    int misses = 0; // consecutive samples in which no engine counter named this adapter
};
struct Sensors
{
    std::set<std::string> wanted;
    PdhQuery query;
    std::vector<std::vector<int>> coreMap;
    std::map<std::wstring,int> processorSlots;
    bool groupedProcessors=false;
    std::vector<double> cores, threads;
    std::vector<Gpu> gpu;
    double cpu = NAN, mem = NAN, memTotal = NAN, disk = NAN, up = NAN, down = NAN;
    std::vector<double> history;
    bool keepHistory=false;
    bool netReady = false;
    std::map<ULONG64, std::pair<ULONG64, ULONG64>> netPrevious;
    ULONG64 netTime = 0, samples = 0;
    // Adapter LUIDs change after a driver update, a TDR or some resumes. The old LUID then matches no
    // counter, so the list is enumerated again instead of holding the last load and VRAM readings.
    bool adaptersStale = false;
    ULONG64 adapterScanSample = 0, adapterScans = 0;
    void invalidateAdapters() { adaptersStale = true; adapterScanSample = 0; }
    const wchar_t *cpuPath() const
    {
        return groupedProcessors?L"\\Processor Information(*)\\% Processor Time":L"\\Processor(*)\\% Processor Time";
    }
    static const wchar_t *diskPath()
    {
        return L"\\PhysicalDisk(_Total)\\Disk Bytes/sec";
    }
    static const wchar_t *gpuPath()
    {
        return L"\\GPU Engine(*)\\Utilization Percentage";
    }
    static const wchar_t *gpuMemPath()
    {
        return L"\\GPU Adapter Memory(*)\\Dedicated Usage";
    }
    bool has(const std::string &k) const
    {
        return wanted.count(k) != 0;
    }
    bool active() const
    {
        return !wanted.empty();
    }
    // Processor numbers restart at zero in every Windows processor group. Both the
    // PDH instance name and each physical core must refer to the same dense slot.
    void setCoreMap(std::vector<std::vector<int>> processors)
    {
        std::map<int,int> slots;
        for(const auto &core:processors)for(int key:core)slots.emplace(key,0);
        groupedProcessors=!slots.empty() && slots.rbegin()->first>=64;
        processorSlots.clear();
        int index=0;
        for(auto &[key,slot]:slots){
            slot=index++;
            auto name=std::to_wstring(key%64);
            if(groupedProcessors)name=std::to_wstring(key/64)+L","+name;
            processorSlots.emplace(std::move(name),slot);
        }
        for(auto &core:processors)for(int &key:core)key=slots.at(key);
        coreMap=std::move(processors);
        threads.assign(slots.size(),NAN);
    }
    void topology()
    {
        std::vector<std::vector<int>> processors;
        DWORD size = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &size);
        if (!size)
            return;
        std::vector<BYTE> buf(size);
        if (!GetLogicalProcessorInformationEx(RelationProcessorCore,
                                              (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf.data(), &size))
            return;
        for (DWORD offset = 0; offset < size;)
        {
            auto p = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf.data() + offset);
            if (!p->Size || p->Size > size - offset)
                break;
            offset += p->Size;
            if (p->Relationship != RelationProcessorCore)
                continue;
            std::vector<int> ids;
            for (WORD g = 0; g < p->Processor.GroupCount; g++)
            {
                auto &mask = p->Processor.GroupMask[g];
                for (int bit = 0; bit < int(sizeof(KAFFINITY) * 8); bit++)
                    if ((mask.Mask >> bit) & 1)
                        ids.push_back(int(mask.Group)*64+bit);
            }
            if (!ids.empty())
                processors.push_back(std::move(ids));
        }
        setCoreMap(std::move(processors));
    }
    void adapters()
    {
        auto previous=gpu;
        adapterScans++;
        adapterScanSample = samples;
        adaptersStale = false;
        IDXGIFactory1 *fac = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&fac)))
            return;
        gpu.clear();
        for (UINT i = 0;; i++)
        {
            IDXGIAdapter1 *a = nullptr;
            if (fac->EnumAdapters1(i, &a) != S_OK)
                break;
            DXGI_ADAPTER_DESC1 d{};
            if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            {
                wchar_t id[48];
                swprintf(id, 48, L"luid_0x%08x_0x%08x", (unsigned)d.AdapterLuid.HighPart,
                         (unsigned)d.AdapterLuid.LowPart);
                Gpu g;
                g.name = d.Description;
                g.luid = id;
                g.total = double(d.DedicatedVideoMemory);
                for(const auto &old:previous)if(old.luid==g.luid){g.load=old.load;g.used=old.used;break;}
                gpu.push_back(g);
            }
            a->Release();
        }
        fac->Release();
    }
    void configure(const std::set<std::string> &next)
    {
        if (next == wanted)
            return;
        wanted = next;
        query.close();
        netReady = false;
        netPrevious.clear();
        if (has("cpu"))
        {
            if (coreMap.empty())
                topology();
            query.add(cpuPath());
        }
        if (has("gpu"))
        {
            if (gpu.empty())
                adapters();
            query.add(gpuPath());
            if(has("vram"))query.add(gpuMemPath());
        }
        if (has("disk"))
            query.add(diskPath());
        if (active())
            sample();
    }
    void network()
    {
        PMIB_IF_TABLE2 table = nullptr;
        if (GetIfTable2(&table) != NO_ERROR)
        {
            netReady = false;
            return;
        }
        std::map<ULONG64, std::pair<ULONG64, ULONG64>> now;
        ULONG64 received = 0, sent = 0;
        bool overlap = false;
        for (ULONG i = 0; i < table->NumEntries; i++)
        {
            auto &row = table->Table[i];
            if (row.OperStatus != IfOperStatusUp || row.Type == IF_TYPE_SOFTWARE_LOOPBACK ||
                !row.InterfaceAndOperStatusFlags.HardwareInterface)
                continue;
            auto id = row.InterfaceLuid.Value;
            auto it = netPrevious.find(id);
            if (it != netPrevious.end() && row.InOctets >= it->second.first &&
                row.OutOctets >= it->second.second)
            {
                received += row.InOctets - it->second.first;
                sent += row.OutOctets - it->second.second;
                overlap = true;
            }
            now[id] = {row.InOctets, row.OutOctets};
        }
        FreeMibTable(table);
        auto t = GetTickCount64();
        if (netReady && overlap && t > netTime)
        {
            up = 1000. * sent / (t - netTime);
            down = 1000. * received / (t - netTime);
        }
        netPrevious.swap(now);
        netTime = t;
        netReady = true;
    }
    void acceptCpuReadings(const std::vector<std::pair<std::wstring,double>> &rows)
    {
        bool validCpu=false;
        for (const auto &[name, v] : rows)
        {
            if (name == L"_Total")
            {
                validCpu=true;
                cpu = std::clamp(v, 0., 100.);
                continue;
            }
            auto slot=processorSlots.find(name);
            if(slot!=processorSlots.end())threads[slot->second]=std::clamp(v,0.,100.);
        }
        cores.clear();
        for (const auto &core : coreMap)
        {
            double sum = 0;
            int count = 0;
            for (int ix : core)
                if (size_t(ix) < threads.size() && std::isfinite(threads[ix]))
                {
                    sum += threads[ix];
                    count++;
                }
            cores.push_back(count ? sum / count : NAN);
        }
        if (keepHistory && validCpu && std::isfinite(cpu))
        {
            history.push_back(cpu);
            if (history.size() > 90)
                history.erase(history.begin());
        }
    }
    void sample()
    {
        samples++;
        query.sample();
        if (has("memory"))
        {
            MEMORYSTATUSEX st{sizeof(st)};
            if (GlobalMemoryStatusEx(&st))
            {
                memTotal = (double)st.ullTotalPhys;
                mem = memTotal - double(st.ullAvailPhys);
            }
        }
        if(has("cpu"))acceptCpuReadings(query.array(cpuPath()));
        if (has("disk"))
            {double sample=query.single(diskPath());if(std::isfinite(sample))disk=sample;}
        if (has("network"))
            network();
        if (has("gpu"))
        {
            // Re-enumerate after a display change or resume, or when an adapter stopped matching.
            if (adaptersStale && (adapterScanSample == 0 || samples >= adapterScanSample + 30))
                adapters();
            auto engine=query.array(gpuPath());
            auto memory=has("vram")?query.array(gpuMemPath()):decltype(engine){};
            for (auto *readings : {&engine, &memory})
                for (auto &item : *readings)
                    std::transform(item.first.begin(), item.first.end(), item.first.begin(),
                                   [](wchar_t c) { return wchar_t(std::towlower(c)); });
            for (auto &g : gpu)
            {
                double load=NAN,used=NAN;
                bool matched=false;
                std::map<std::wstring, double> sums;
                for (auto &[name, n] : engine)
                {
                    auto pos = name.find(g.luid);
                    if (pos == std::wstring::npos)
                        continue;
                    matched=true;
                    auto phys = name.find(L"_phys_", pos);
                    if (phys != std::wstring::npos)
                        sums[name.substr(phys)] += n;
                }
                for (auto &[key, v] : sums)
                    load = std::isfinite(load) ? std::max(load, v) : v;
                if (std::isfinite(load))g.load=std::clamp(load,0.,100.);
                for (auto &[name, n] : memory)
                    if (name.find(g.luid) != std::wstring::npos)
                        used = std::isfinite(used) ? used + n : n;
                if(std::isfinite(used))g.used=used;
                if(matched || engine.empty())g.misses=0;
                else if(++g.misses>=3){
                    // Nothing runs on this adapter, or its LUID is gone. Never show a frozen value:
                    // an idle adapter reads 0 %, and the list is checked again for a changed LUID.
                    g.load=0;
                    if(!std::isfinite(used))g.used=NAN;
                    adaptersStale=true;
                }
            }
        }
    }
};
