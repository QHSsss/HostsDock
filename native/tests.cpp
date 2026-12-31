#ifndef HOSTSDOCK_TEST
#error This file belongs to the isolated test target.
#endif
#include "files.hpp"
#include "updates.hpp"
#include <cstdio>
#include <stdexcept>
#include <algorithm>

using namespace dock;
static int checks = 0;
void require(bool ok, const char* reason) {
    if (!ok) fail(reason);
    ++checks;
}

template <class F> void rejected(F task, const char* why) {
    try {
        task();
    } catch (const std::exception&) {
        ++checks;
        return;
    }
    fail(why);
}

void rulesTest() {
    const string id = "00112233445566778899aabb";
    Profile p{id, "本地开发", "blue", "192.0.2.1 api.example.test\n"};
    const string shared = "127.0.0.1 static.test";
    auto old = Document::parse("# 原件\r\n192.0.2.2 api.example.test\r\n");
    const string env = "# >>> HostsDock " + id + " 0 full\r\n" + shared +
                       "\r\n\r\n# --- HostsDock environment\r\n192.0.2.1 api.example.test\r\n# <<< HostsDock\r\n";
    require(old.applyEnvironment(p, shared) == env, "整份替换须兼容既有标记和分隔空行");
    auto doc = Document::parse(env);
    require(doc.base.empty() && doc.active == id && doc.common == shared && doc.whole, "环境解析错误");
    require(doc.rules() == shared + "\n\n192.0.2.1 api.example.test", "管理段不能进入编辑器");
    require(asProfile(env) == doc.rules() + "\n", "另存配置错误");
    auto updated = doc.updateCommon("::1 api.example.test", "外部草稿");
    require(Document::parse(updated).content == doc.content && updated.find("外部草稿") == string::npos,
            "公共规则不应写入未应用的环境草稿");
    require(Document::parse(doc.updateCommon("", "")).content == doc.content, "清空公共段丢失环境");
    rejected([&] { doc.updateCommon("127.0.0.1 API.example.test.", ""); }, "域名冲突未拦截");
    rejected([&] { doc.applyEnvironment(p, "not-an-ip host"); }, "无效地址应失败");
    rejected([&] { doc.applyEnvironment(p, "127.0.0.1 https://host:88"); }, "域名含端口或协议");
    rejected([&] { doc.applyEnvironment(p, "# <<< HostsDock"); }, "保留标记未拦截");
    rejected([&] { Document::parse(env + env); }, "重复标记");
    rejected([&] { Document::parse(env.substr(0, env.size() - 20)); }, "不完整标记");
    rejected([&] { doc.disable(""); }, "还原缺少原文件");
    rejected([&] { doc.disable(sha256("other") + "\n" + old.raw); }, "还原摘要失效");
    auto gap = env;
    gap.erase(gap.find("\r\n\r\n"), 2);
    auto prev = Document::parse(gap);
    require(prev.missingGap && prev.updateCommon(shared, "") == env, "兼容旧版间距");
    auto legacy = Document::parse("# >>> HostsDock " + id + " 0 full\n" + shared +
                                  "\n\n192.0.2.1 api.example.test\n# <<< HostsDock\n");
    require(Document::parse(legacy.updateCommon("127.0.0.1 foo.test", p.content)).content == clean(p.content),
            "兼容旧版环境边界");
    rejected([&] { legacy.updateCommon("127.0.0.1 foo.test", "127.0.0.1 changed.test"); }, "不能猜测旧版环境边界");
    const string original = "\xef\xbb\xbf# 一行\n127.0.0.1 foo.test";
    auto standalone = Document::parse(Document::parse(original).updateCommon(shared, ""));
    require(standalone.active == "common" && standalone.base == original && !standalone.whole,
            "独立公共区误替换系统内容");
    require(standalone.updateCommon("", "") == original, "删除独立公共区应还原");
    rejected([&] { standalone.updateCommon("192.0.2.5 foo.test", ""); }, "保留区冲突");
    const string gbk = "# \xd6\xd0\xce\xc4\r\n# 测试\n";
    require(displayText(gbk) == "# 中文\n# 测试\n", "混合编码预览");
    require(sha256("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "摘要格式");
    rejected([&] { Document::parse(string(maxHosts + 1, 'x')); }, "文件超限");
    rejected([&] { doc.applyEnvironment(p, string(maxRules, ' ')); }, "规则合并超限");
    require(Document::parse(env + "# 外部\n").disable(sha256(original) + "\n" + original) ==
                original + "\r\n# 外部\n",
            "还原丢失外部追加内容");
}

void storeTest(const wstring& root) {
    auto file = root + L"\\sample.hosts";
    auto source = string("# original\r\n192.0.2.2 api.example.test");
    saveFile(file, source, false);
    Library lib(root, file);
    lib.open();
    require(read(file) == source && lib.history().empty(), "启动不能写入系统文件");
    auto data = lib.profiles;
    data[0].content = "127.0.0.1 assets.test";
    auto first = data[1].id, second = data[2].id;
    auto original = lib.backup(source, "切换前 / 甲", true);
    auto history = lib.history();
    require(history.size() == 1 && history[0].manual && history[0].label == "切换前 / 甲" &&
                lib.snapshot(original) == source,
            "备份备注及原文兼容");
    rejected([&] { lib.snapshot("../sample.hosts"); }, "只能读备份目录");
    rejected([&] { lib.removeBackup("", sha256(source)); }, "不能删除当前文件");
    rejected([&] { lib.removeBackup(original, "wrong"); }, "删除前校验失效");
    auto stale = lib;
    lib.save(data);
    rejected([&] { stale.save(stale.profiles); }, "并发保存校验");
    data[2].name = data[1].name;
    rejected([&] { lib.save(data); }, "重复名称");
    auto plan = lib.preview({Action::Environment, first}, sha256(source));
    require(read(file) == source && lib.history().size() == 1, "预览不能写入");
    saveFile(file, source + "\n", true);
    rejected([&] { lib.commit(plan); }, "预览后外部改动");
    saveFile(file, source, true);
    lib.commit(plan);
    require(lib.history().size() == 2 && read(file) == plan.after, "整份切换和自动备份");
    data = lib.profiles;
    data.erase(data.begin() + 1);
    rejected([&] { lib.save(data); }, "不能删除生效环境");
    data = lib.profiles;
    data[0].content = "127.0.0.2 assets.test";
    lib.save(data);
    auto common = lib.preview({Action::Common}, sha256(read(file)));
    lib.commit(common);
    require(Document::parse(read(file)).active == first, "公共区更新保留环境");
    auto saved = lib.backup(read(file), "", true);
    auto secondPlan = lib.preview({Action::Environment, second}, sha256(read(file)));
    lib.commit(secondPlan);
    auto restore = lib.preview({Action::ManagedRestore, "", saved, sha256(lib.snapshot(saved))}, sha256(read(file)));
    require(Document::parse(restore.after).active == first, "仅软件规则预览错误");
    lib.commit(restore);
    auto stopAfterRestore = lib.preview({Action::Disable}, sha256(read(file)));
    require(stopAfterRestore.after == source, "仅恢复软件规则后应能还原本轮原件");
    lib.commit(lib.preview({Action::Environment, second}, sha256(read(file))));
    lib.removeBackup(saved, sha256(lib.snapshot(saved)));
    rejected([&] { lib.commit(restore); }, "删除后不能继续恢复");
    lib.commit(lib.preview({Action::Disable}, sha256(read(file))));
    require(read(file) == source, "连续切换后还原第一份原件");
    lib.commit(lib.preview({Action::Environment, second}, sha256(source)));
    lib.commit(lib.preview({Action::FullRestore, "", original, sha256(source)}, sha256(read(file))));
    require(read(file) == source, "整份恢复原始字节");
    const auto legacyCommon = string("# >>> HostsDock common 0 full\r\n127.0.0.2 assets.test\r\n# <<< HostsDock\r\n");
    saveFile(file, legacyCommon, true);
    auto commented = lib.profiles;
    commented[0].content = "# 127.0.0.2 assets.test";
    lib.save(commented);
    auto noRules = lib.preview({Action::Common}, sha256(legacyCommon));
    require(noRules.after == source && read(file) == legacyCommon, "旧版整份公共规则注释后应预览还原原件");
    lib.commit(noRules);
    lib.save(data);
    auto active = lib.preview({Action::Environment, first}, sha256(source));
    {
        Handle locked(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        require(bool(locked), "占用场景初始化");
        rejected([&] { replaceChecked(file, sha256(source), active.after); }, "只读共享占用不应覆盖");
        require(read(file) == source, "占用失败必须保留原件");
    }
    {
        Handle shared(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, 0, nullptr));
        require(bool(shared), "可共享写入初始化");
        replaceChecked(file, sha256(source), active.after);
        require(read(file) == active.after, "共享冲突回退写入");
    }
    auto reloaded = Library(root, file);
    reloaded.open();
    require(reloaded.revision == lib.revision && reloaded.profiles[1].id == first, "兼容配置重启读取");
    const auto valid = read(root + L"\\profiles.json");
    saveFile(root + L"\\profiles.json", "invalid", true);
    rejected([&] { reloaded.open(); }, "配置格式损坏");
    require(read(root + L"\\profiles.json") == "invalid", "不能覆盖损坏的配置");
    saveFile(root + L"\\profiles.json", valid, true);
    reloaded.open();
    require(reloaded.revision == sha256(valid) && reloaded.profiles[0].content == data[0].content,
            "修复后应能重新加载配置库");
}

void updateTest() {
    // 仅用本地数据验证升级规则，构建不依赖当前线上版本。
    string binary = "MZ-test";
    const Release release{"v0.10.0", sha256(binary), binary.size()};
    auto response = [&](const string& tag, const string& digest) {
        return "{\"tag_name\":\"" + tag +
               "\",\"draft\":false,\"prerelease\":false,\"assets\":[{\"name\":\"HostsDock-" + tag +
               "-win-x64.exe\",\"state\":\"uploaded\",\"size\":7,\"digest\":\"" + digest + "\"}]}";
    };
    string valid = response(release.tag, "sha256:" + release.digest);
    auto next = checkMetadata(valid, "v0.9.9");
    require(next && next->tag == release.tag && next->digest == release.digest, "须按版本号而非字符串排序");
    require(bool(checkMetadata(valid, "v0.10.0-beta.1")), "同号正式版优先于预览版");
    require(!checkMetadata(valid, "v0.10.0") && !checkMetadata(valid, "v1.0.0"), "不重复更新或降级");
    rejected([&] { checkMetadata(response("v1.2.3", ""), "v0.3.0"); }, "缺失校验值不能更新");
    rejected([&] { checkMetadata(response("v1.2.3-beta.1", "sha256:" + release.digest), "v0.3.0"); },
             "拒绝非正式发布");
    rejected([&] { checkMetadata("{}", "v0.3.0"); }, "拒绝无效版本信息");
    rejected([&] { checkMetadata(valid, "v0.0.0"); }, "开发环境禁止在线更新");
    require(approvedURL(L"https://release-assets.githubusercontent.com/photo") &&
                !approvedURL(L"http://github.com/x") && !approvedURL(L"https://github.com.invalid/") &&
                !approvedURL(L"https://github.com/other/asset"),
            "限制下载域名及路径");
    verifyPackage(binary, release);
    rejected([&] { verifyPackage(binary + "!", release); }, "长度校验");
    rejected([&] { verifyPackage("MZ-Test", release); }, "摘要校验");
    auto diff = differences("a\nb\nc\n", "a\nd\nc\n");
    require(diff.find("- b\n+ d\n") != string::npos, "替换对比");
    require(differences("", "a\n").find("+ a") != string::npos, "新增对比");
    require(differences("b\n", "").find("- b") != string::npos, "移除对比");
    require(differences(string(3 * maxRules, 'z'), "").empty(), "大文件应回退全文");
}

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc != 2) fail("必须指定构建缓存目录");
        auto root = wstring(argv[1]) + L"\\test-" + wide(randomID());
        if (!CreateDirectoryW(root.c_str(), nullptr)) fail("无法创建隔离测试目录");
        rulesTest();
        storeTest(root);
        updateTest();
        printf("Native checks passed: %d\n", checks);
        return 0;
    } catch (const std::exception& e) {
        fprintf(stderr, "FAILED: %s\n", e.what());
        return 1;
    }
}
