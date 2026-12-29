#include "mods.hpp"
#include <cassert>
#include <iostream>

using namespace package::mods;
using package::Path;

void makeZip(const Path& file,std::initializer_list<std::pair<const char*,const char*>> entries) {
    mz_zip_archive zip{};
    assert(mz_zip_writer_init_heap(&zip,0,0));
    for(auto [name,data]:entries)
        assert(mz_zip_writer_add_mem(&zip,name,data,strlen(data),6));
    void* data{};
    size_t size{};
    assert(mz_zip_writer_finalize_heap_archive(&zip,&data,&size));
    std::ofstream(file,std::ios::binary).write(static_cast<char*>(data),size);
    mz_free(data);
    assert(mz_zip_writer_end(&zip));
}

std::string read(const Path& path) {
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in),{}};
}

int main() {
    auto base=fs::absolute(Path("build")/("mod test "+std::to_string(GetCurrentProcessId())));
    assert(fs::create_directory(base));
    auto inbox=base/"mods",docs=base/"documents"/"mod";
    Session empty;
    empty.prepare(base,docs);
    assert(empty.fingerprint.empty() && empty.nativePaths.empty());
    empty.mountData(docs.parent_path());
    assert(!fs::exists(docs.parent_path()/"dlc_load.json"));
    assert(fs::is_directory(inbox) && !fs::exists(docs));
    fs::create_directories(docs);
    auto playset=docs.parent_path()/"dlc_load.json";
    std::string prior=R"({"enabled_mods": [ "mod/sample.mod" ], "disabled_dlcs":["other"]})";
    std::ofstream(playset)<<prior;
    std::string initial;
    std::ofstream(docs/"existing.mod")<<"preserve";
    std::ofstream(inbox/"ignored.zip.disabled")<<"disabled";
    makeZip(inbox/"B.zip",{{"common/defines/sample.lua","test"}});
    makeZip(inbox/"a.ZIP",{{"nested/descriptor.mod","name=\"Nested\"\npath=\"wrong\"\narchive=\"wrong\"\nreplace_path=\"common/ideas\""},
                            {"nested/common/ideas/test.txt","ok"}});
    {
        Session session;
        session.prepare(base,docs);
        initial=session.fingerprint;
        assert(initial.size()==64);
        session.mountData(docs.parent_path());
        assert(read(playset).find("\"mod/sample.mod\" ,\"mod/blitzlink_")!=std::string::npos);
        assert(read(playset).find("\"other\"")!=std::string::npos);
        assert(read(playset).find(R"("mod/blitzlink_session_0.mod","mod/blitzlink_session_1.mod"])")!=std::string::npos);
        auto first=read(docs/"blitzlink_session_0.mod"),second=read(docs/"blitzlink_session_1.mod");
        assert(first.starts_with("name=\"Nested\"") && first.find("wrong")==first.npos);
        assert(first.find("replace_path=\"common/ideas\"")!=first.npos);
        assert(second.starts_with("name=\"B\""));
        Path root;
        for(auto& entry:fs::directory_iterator(base))
            if(entry.path().filename().wstring().starts_with(L"blitzlink_")) root=entry.path();
        assert(!root.empty());
        assert(read(root/"0/nested/common/ideas/test.txt")=="ok");
        assert(read(root/"1/common/defines/sample.lua")=="test");
        assert(first.find(utf8(root/"0/nested"))!=first.npos);
    }
    assert(read(playset)==prior);
    {
        Session repeat;
        repeat.prepare(base,docs);
        assert(repeat.fingerprint==initial);
    }
    makeZip(inbox/"B.zip",{{"common/defines/sample.lua","edit"}});
    {
        Session changed;
        changed.prepare(base,docs);
        assert(changed.fingerprint!=initial);
    }
    auto clean=[&](){
        assert(read(docs/"existing.mod")=="preserve");
        assert(std::distance(fs::directory_iterator(docs),fs::directory_iterator{})==1);
        assert(std::distance(fs::directory_iterator(base),fs::directory_iterator{})==2);
    };
    clean();
    std::ofstream(playset)<<"{invalid}";
    try {
        Session invalid;
        invalid.prepare(base,docs);
        invalid.mountData(docs.parent_path());
        assert(false);
    } catch(const Error&) {}
    assert(read(playset)=="{invalid}");
    std::ofstream(playset)<<prior;
    clean();
    auto bad=inbox/"z.zip";
    auto rejected=[&](){
        try { Session session; session.prepare(base,docs); assert(false); }
        catch(const Error& e){assert(e.message.starts_with(L"z.zip")); }
        clean();
    };
    std::ofstream(bad)<<"invalid";
    rejected();
    for(auto path:{"/absolute","C:/drive","common/file:stream","..\\escape"}) {
        try {safePath(path); assert(false);} catch(const Error&){}
    }
    for(auto path:{"../escape","common/aux.txt","readme.txt"}) {
        makeZip(bad,{{path,"bad"}});
        rejected();
    }
    makeZip(bad,{{"common/a","1"},{"common/A","2"}});
    rejected();
    makeZip(bad,{{"a/descriptor.mod","1"},{"b/descriptor.mod","2"}});
    rejected();
    for(auto name:{"../escape.dll","C:/test.dll","test.dll\nsecond.dll","missing.dll","test.exe"}) {
        makeZip(bad,{{"native.plugin",name},{"test.dll","fixture"}});
        rejected();
    }
    makeZip(bad,{{"blitzlink.dll","fixture"},{"data/descriptor.mod","companion"}});
    rejected();
    makeZip(bad,{{"native.plugin","Demo.dll"},{"Demo.dll","fixture"},{"ui/interface/Demo_panel.gui","old"}});
    rejected();
    makeZip(bad,{{"native.plugin","Demo.dll"},{"Demo.dll","fixture"},{"other/native.plugin","Demo.dll"}});
    rejected();
    makeZip(bad,{{"bundle/native.plugin","Demo.dll\r\n"},{"bundle/Demo.dll","main"},{"bundle/helper.dll","helper"}});
    {
        Session named;
        named.prepare(base,docs);
        assert(Path(named.nativePaths).filename()=="Demo.dll" && read(named.nativePaths)=="main");
    }
    clean();
    Budget budget{1,1};
    try {unpack(inbox/"B.zip",base/"limit",budget); assert(false);} catch(const Error&){}
    fs::remove(bad);
    makeZip(inbox/"00.zip",{{"package/native.plugin","Demo.dll"},{"package/Demo.dll","fixture"},
        {"package/data/descriptor.mod","name=\"Companion\""},{"package/data/common/sample.txt","fixture"}});
    {
        Session mixed;
        mixed.prepare(base,docs);
        mixed.mountData(docs.parent_path());
        assert(read(playset).find("mod/blitzlink_session_0.mod")!=std::string::npos);
        assert(read(mixed.nativePaths)=="fixture");
        auto data=Path(mixed.nativePaths).parent_path()/"data";
        assert(read(docs/"blitzlink_session_0.mod").find(utf8(data))!=std::string::npos);
        assert(read(data/"common/sample.txt")=="fixture");
    }
    clean();
    assert(read(playset)==prior);
    fs::remove_all(base);
    std::cout<<"PASS: ZIP discovery, playset order, descriptors, extraction, rejection and cleanup\n";
}
