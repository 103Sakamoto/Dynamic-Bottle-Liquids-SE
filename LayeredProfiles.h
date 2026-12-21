#pragma once
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace dblconfig {
struct LiquidCoverage {
    float alphaOverride;
    bool explicitCoverage;
};

inline LiquidCoverage ReadLiquidCoverage(const nlohmann::json& profile, bool fixedNativeCoverage){
    const float opacity=profile.value("liquid_opacity",0.f);
    if(!std::isfinite(opacity)||opacity<0.f||opacity>1.f)throw std::runtime_error("Invalid liquid opacity");
    const bool explicitCoverage=profile.value("fixed_liquid_opacity",false);
    const bool overrideAlpha=explicitCoverage||fixedNativeCoverage||opacity==1.f;
    return {overrideAlpha?opacity:0.f,explicitCoverage};
}

struct ProfileDocuments {
    nlohmann::json values=nlohmann::json::array();
    std::map<std::string,std::filesystem::path> source;
    std::vector<std::filesystem::path> files;
    std::vector<std::string> warnings;
    size_t overrides=0;
};
inline std::string PathToUtf8(const std::filesystem::path& path){
    const auto utf8=path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()),utf8.size());
}
inline std::wstring LowerWide(std::wstring value){
    for(auto& c:value)if(c>=L'A'&&c<=L'Z')c=wchar_t(c-L'A'+L'a');
    return value;
}
inline std::string Lower(std::string value){
    for(auto& c:value)c=char(std::tolower(static_cast<unsigned char>(c)));
    return value;
}
// Startup-only merge. Names match the case-sensitive NIF tags used by the renderer.
// Later files override only explicitly supplied fields. Arrays/objects are atomic.
inline ProfileDocuments ReadProfiles(const std::filesystem::path& base,bool isolateLayers=false){
    ProfileDocuments result;
    const auto folder=base.parent_path()/"profiles.d";
    std::vector<std::filesystem::path> patches;
    std::error_code ec;
    if(std::filesystem::is_directory(folder,ec))
        for(const auto& entry:std::filesystem::directory_iterator(folder,ec))
            if(entry.is_regular_file(ec)&&LowerWide(entry.path().extension().wstring())==L".json")patches.push_back(entry.path());
    std::sort(patches.begin(),patches.end(),[](const auto& a,const auto& b){
        const auto ax=a.filename().wstring(),by=b.filename().wstring();
        const auto x=LowerWide(ax),y=LowerWide(by);
        return x==y?ax<by:x<y;
    });
    std::vector<std::filesystem::path> candidates;
    candidates.reserve(1+patches.size());
    candidates.push_back(base);
    candidates.insert(candidates.end(),patches.begin(),patches.end());
    std::map<std::string,size_t> indices;
    for(size_t fileIdx=0;fileIdx<candidates.size();++fileIdx){
        const auto& path=candidates[fileIdx];
        const bool isLayer=fileIdx>0;
        try{
            std::ifstream input(path);if(!input)throw std::runtime_error("Cannot open file");
            auto rows=nlohmann::json::parse(input);
            if(!rows.is_array())throw std::runtime_error("Expected an array of named profile objects");
            std::set<std::string> seen;
            for(const auto& row:rows){
                if(!row.is_object()||!row.contains("name")||!row.at("name").is_string())throw std::runtime_error("Profile requires a string name");
                auto name=row.at("name").get<std::string>();
                if(!name.starts_with("DBL_SSE_")||name.size()==8)throw std::runtime_error("Invalid runtime profile tag: "+name);
                if(!seen.insert(name).second)throw std::runtime_error("Duplicate profile in one file: "+name);
                for(auto it=row.begin();it!=row.end();++it)if(it.value().is_null())throw std::runtime_error(name+": null is not a setting override ("+it.key()+")");
            }
            for(const auto& row:rows){
                auto name=row.at("name").get<std::string>();
                if(auto found=indices.find(name);found!=indices.end()){
                    result.values[found->second].update(row);++result.overrides;
                }else{indices.emplace(name,result.values.size());result.values.push_back(row);}
                result.source[name]=path;
            }
            result.files.push_back(path);
        }catch(const std::exception& e){
            const auto msg=PathToUtf8(path)+": "+e.what();
            if(isolateLayers&&isLayer){
                result.warnings.push_back(msg);
                continue;
            }
            throw std::runtime_error(msg);
        }
    }
    return result;
}
}
