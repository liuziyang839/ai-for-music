// Independent VST3 ABI inspection using the installed SDK headers.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <ARAVST3.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {
using namespace Steinberg;

std::string quote(const std::string& value) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c < 32) {
            char escaped[7];
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", c);
            out << escaped;
        } else out << c;
    }
    out << '"';
    return out.str();
}

template<size_t Size> std::string text(const char (&value)[Size]) {
    return {value, std::find(value, value + Size, '\0')};
}

std::string utf8(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}

std::string uid(const TUID value) {
    GUID guid;
    std::memcpy(&guid, value, sizeof(guid));
    char result[37];
    std::snprintf(result, sizeof(result), "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
        guid.Data1, guid.Data2, guid.Data3, guid.Data4[0], guid.Data4[1], guid.Data4[2],
        guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
    return result;
}

std::string describe(const ARA::ARAFactory* factory) {
    if (factory == nullptr) return "null";
    std::ostringstream out;
    out << "{\"structSize\":" << factory->structSize;
    if (factory->structSize >= offsetof(ARA::ARAFactory, version) + sizeof(factory->version)) {
        out << ",\"lowestApiGeneration\":" << factory->lowestSupportedApiGeneration
            << ",\"highestApiGeneration\":" << factory->highestSupportedApiGeneration
            << ",\"supportsARA2\":" << (factory->highestSupportedApiGeneration >= ARA::kARAAPIGeneration_2_0_Final ? "true" : "false")
            << ",\"factoryId\":" << quote(factory->factoryID ? factory->factoryID : "")
            << ",\"pluginName\":" << quote(factory->plugInName ? factory->plugInName : "")
            << ",\"version\":" << quote(factory->version ? factory->version : "");
    }
    out << '}';
    return out.str();
}

template<class Interface> std::string query(FUnknown* object, const char* name, const TUID iid) {
    Interface* result = nullptr;
    const auto code = object->queryInterface(iid, reinterpret_cast<void**>(&result));
    std::ostringstream out;
    out << "{\"interface\":" << quote(name) << ",\"iid\":" << quote(uid(iid))
        << ",\"result\":" << code << ",\"supported\":" << (code == kResultOk && result ? "true" : "false");
    if (code == kResultOk && result != nullptr) {
        if constexpr (!std::is_same_v<Interface, ARA::IPlugInEntryPoint2>)
            out << ",\"araFactory\":" << describe(result->getFactory());
        result->release();
    }
    out << '}';
    return out.str();
}

std::string queries(FUnknown* object) {
    return "[" + query<ARA::IMainFactory>(object, "IMainFactory", ARA::IMainFactory_iid)
        + "," + query<ARA::IPlugInEntryPoint>(object, "IPlugInEntryPoint", ARA::IPlugInEntryPoint_iid)
        + "," + query<ARA::IPlugInEntryPoint2>(object, "IPlugInEntryPoint2", ARA::IPlugInEntryPoint2_iid) + "]";
}

struct Release {
    void operator()(FUnknown* value) const { if (value) value->release(); }
};

struct ClassRecord {
    PClassInfo info;
    PClassInfo2 extended;
    tresult infoResult = kResultFalse;
    tresult extendedResult = kResultFalse;
    std::string mainFactory = "null";
    std::string component = "null";
};

struct Report {
    std::filesystem::path modulePath;
    PFactoryInfo factoryInfo {};
    tresult factoryInfoResult = kResultFalse;
    tresult factory2Result = kResultFalse;
    int32 classCount = 0;
    bool initDllPresent = false;
    std::string factoryQueries = "[]";
    std::string stage = "starting";
    std::vector<ClassRecord> classes;

    void write(const std::filesystem::path& output) const {
        std::ofstream out(output, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("Cannot write probe report");
        out << "{\"modulePath\":" << quote(utf8(modulePath)) << ",\"stage\":" << quote(stage)
            << ",\"initDllPresent\":" << (initDllPresent ? "true" : "false")
            << ",\"factoryInfoResult\":" << factoryInfoResult
            << ",\"factoryVendor\":" << quote(text(factoryInfo.vendor))
            << ",\"factory2QueryResult\":" << factory2Result
            << ",\"factoryInterfaces\":" << factoryQueries
            << ",\"classCount\":" << classCount << ",\"classes\":[";
        for (size_t index = 0; index < classes.size(); ++index) {
            const auto& row = classes[index];
            if (index) out << ',';
            out << "{\"index\":" << index << ",\"infoResult\":" << row.infoResult
                << ",\"cid\":" << quote(uid(row.info.cid))
                << ",\"category\":" << quote(text(row.info.category))
                << ",\"name\":" << quote(text(row.info.name))
                << ",\"cardinality\":" << row.info.cardinality
                << ",\"isARAMainFactoryClass\":" << (text(row.info.category) == kARAMainFactoryClass ? "true" : "false")
                << ",\"extendedInfoResult\":" << row.extendedResult
                << ",\"vendor\":" << quote(text(row.extended.vendor))
                << ",\"version\":" << quote(text(row.extended.version))
                << ",\"sdkVersion\":" << quote(text(row.extended.sdkVersion))
                << ",\"subCategories\":" << quote(text(row.extended.subCategories))
                << ",\"mainFactoryInstance\":" << row.mainFactory
                << ",\"componentInstance\":" << row.component << '}';
        }
        out << "]}\n";
    }
};

struct Module {
    HMODULE handle = nullptr;
    bool initialized = false;
    ~Module() {
        if (initialized) {
            if (auto exit = reinterpret_cast<bool(*)()>(GetProcAddress(handle, "ExitDll"))) exit();
        }
        if (handle) FreeLibrary(handle);
    }
};

int run(const std::filesystem::path& modulePath, const std::filesystem::path& output, bool components) {
    Report report;
    report.modulePath = std::filesystem::absolute(modulePath);
    report.write(output);
    Module module;
    module.handle = LoadLibraryExW(report.modulePath.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!module.handle) throw std::runtime_error("LoadLibraryExW failed, Windows error " + std::to_string(GetLastError()));
    if (auto init = reinterpret_cast<bool(*)()>(GetProcAddress(module.handle, "InitDll"))) {
        report.initDllPresent = true;
        if (!init()) throw std::runtime_error("InitDll returned false");
        module.initialized = true;
    }
    auto getFactory = reinterpret_cast<IPluginFactory*(*)()>(GetProcAddress(module.handle, "GetPluginFactory"));
    if (!getFactory) throw std::runtime_error("GetPluginFactory is unavailable");
    std::unique_ptr<IPluginFactory, Release> factory(getFactory());
    if (!factory) throw std::runtime_error("GetPluginFactory returned null");
    report.factoryInfoResult = factory->getFactoryInfo(&report.factoryInfo);
    report.factoryQueries = queries(factory.get());
    IPluginFactory2* factory2 = nullptr;
    report.factory2Result = factory->queryInterface(IPluginFactory2_iid, reinterpret_cast<void**>(&factory2));
    std::unique_ptr<IPluginFactory2, Release> keepFactory2(factory2);
    report.classCount = factory->countClasses();
    if (report.classCount < 0 || report.classCount > 4096) throw std::runtime_error("Invalid factory class count");
    for (int32 index = 0; index < report.classCount; ++index) {
        ClassRecord row;
        row.infoResult = factory->getClassInfo(index, &row.info);
        if (factory2) row.extendedResult = factory2->getClassInfo2(index, &row.extended);
        report.classes.push_back(row);
    }
    report.stage = "factory-enumeration-complete";
    report.write(output);
    for (auto& row : report.classes) {
        if (row.infoResult != kResultOk) continue;
        if (text(row.info.category) == kARAMainFactoryClass) {
            ARA::IMainFactory* instance = nullptr;
            const auto result = factory->createInstance(row.info.cid, ARA::IMainFactory_iid, reinterpret_cast<void**>(&instance));
            std::unique_ptr<ARA::IMainFactory, Release> keepInstance(instance);
            std::ostringstream value;
            value << "{\"createResult\":" << result;
            if (result == kResultOk && instance) value << ",\"araFactory\":" << describe(instance->getFactory());
            value << '}';
            row.mainFactory = value.str();
        }
        if (components && text(row.info.category) == kVstAudioEffectClass) {
            Vst::IComponent* instance = nullptr;
            report.stage = "creating-audio-component";
            report.write(output);
            const auto result = factory->createInstance(row.info.cid, Vst::IComponent_iid, reinterpret_cast<void**>(&instance));
            std::unique_ptr<Vst::IComponent, Release> keepInstance(instance);
            std::ostringstream value;
            value << "{\"createResult\":" << result << ",\"initialized\":false";
            if (result == kResultOk && instance) value << ",\"interfaces\":" << queries(instance);
            value << '}';
            row.component = value.str();
        }
        report.stage = "class-inspection-complete";
        report.write(output);
    }
    report.stage = "complete";
    report.write(output);
    return 0;
}
}

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc < 3 || argc > 4) return 2;
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int result = 1;
    try {
        result = run(argv[1], argv[2], argc == 4 && std::wstring(argv[3]) == L"--components");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
