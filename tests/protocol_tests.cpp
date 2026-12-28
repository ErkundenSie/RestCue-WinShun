#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "winshun.h"

#include <iostream>
#include <string>
#include <vector>

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::cerr << "FAIL at line " << __LINE__ << ": " #expr "\n"; \
        return 1; \
    } \
} while (0)

namespace {

bool readResponseById(winshun::detail::LineReader& reader, long long expectId, winshun::Json& out,
                      std::vector<winshun::Json>& notifications) {
    std::string line;
    for (int guard = 0; guard < 100; ++guard) {
        if (!reader.next(line)) return false;
        auto parsed = winshun::Json::parse(line);
        if (!parsed || !parsed->isObject()) return false;
        if ((*parsed).has("method") && !(*parsed).has("id")) {
            notifications.push_back(*parsed);
            continue;
        }
        if ((*parsed)["id"].isNumber() && (*parsed)["id"].toInt() == expectId) {
            out = *parsed;
            return true;
        }
    }
    return false;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: protocol_tests <path-to-RestCuePlugin.exe>\n";
        return 2;
    }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE childInRd = nullptr, childInWr = nullptr;
    HANDLE childOutRd = nullptr, childOutWr = nullptr;
    CHECK(CreatePipe(&childInRd, &childInWr, &sa, 0));
    CHECK(CreatePipe(&childOutRd, &childOutWr, &sa, 0));
    CHECK(SetHandleInformation(childInWr, HANDLE_FLAG_INHERIT, 0));
    CHECK(SetHandleInformation(childOutRd, HANDLE_FLAG_INHERIT, 0));

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = childInRd;
    si.hStdOutput = childOutWr;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + winshun::wide(argv[1]) + L"\"";
    CHECK(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                         CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
    CloseHandle(childInRd);
    CloseHandle(childOutWr);

    winshun::detail::LineReader reader(childOutRd);
    std::vector<winshun::Json> notices;
    auto sendRpc = [&](const winshun::Json& msg) {
        return winshun::detail::writeLine(msg.dump(), childInWr);
    };

    // 1. Initialize
    CHECK(sendRpc(winshun::Json::Object {
        {"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"},
        {"params", winshun::Json::Object {
            {"protocolVersion", "1"},
            {"locale", "zh"},
            {"theme", "light"},
            {"pluginDir", "."},
            {"dataDir", "."},
            {"capabilities", winshun::Json::Object {{"hostUi", true}}},
            {"settings", winshun::Json::Object {
                {"workMinutes", 25}, {"restSeconds", 15}, {"opacity", 65}, {"forceRest", false}
            }}
        }}
    }));
    winshun::Json resp;
    CHECK(readResponseById(reader, 1, resp, notices));
    CHECK(resp["result"]["name"].toString() == "erkundensie.restcue");

    // 2. Empty query (normal)
    CHECK(sendRpc(winshun::Json::Object {
        {"jsonrpc", "2.0"}, {"id", 2}, {"method", "query"},
        {"params", winshun::Json::Object {{"queryId", 1}, {"command", "restcue"}, {"trigger", "keyword"}, {"keyword", "rest"}, {"text", ""}}}
    }));
    CHECK(readResponseById(reader, 2, resp, notices));
    CHECK(resp["result"]["rerun"].toInt() == 1);
    const auto& items = resp["result"]["items"].toArray();
    CHECK(items.size() >= 4);
    CHECK(items[0]["id"].toString() == "status");
    CHECK(items[0]["title"].toString().find("工作中") != std::string::npos);

    // 3. Invalid / unmatched filter query
    CHECK(sendRpc(winshun::Json::Object {
        {"jsonrpc", "2.0"}, {"id", 3}, {"method", "query"},
        {"params", winshun::Json::Object {{"queryId", 2}, {"command", "restcue"}, {"trigger", "keyword"}, {"keyword", "rest"}, {"text", "zzzz_nonexistent_xyz"}}}
    }));
    CHECK(readResponseById(reader, 3, resp, notices));
    CHECK(resp["result"]["items"].toArray().size() == 1);
    CHECK(resp["result"]["items"].toArray()[0]["id"].toString() == "empty");
    CHECK(resp["result"]["items"].toArray()[0]["valid"].toBool(true) == false);

    // 4. Tray menu
    CHECK(sendRpc(winshun::Json::Object {{"jsonrpc", "2.0"}, {"id", 4}, {"method", "trayMenu"}, {"params", winshun::Json::Object {}}}));
    CHECK(readResponseById(reader, 4, resp, notices));
    CHECK(resp["result"]["items"].toArray().size() >= 6);

    // 5. Action: pause -> verify paused state in query -> resume
    CHECK(sendRpc(winshun::Json::Object {
        {"jsonrpc", "2.0"}, {"id", 5}, {"method", "action"},
        {"params", winshun::Json::Object {
            {"command", "restcue"}, {"action", "default"}, {"text", ""},
            {"item", winshun::Json::Object {{"id", "toggle_pause"}}}
        }}
    }));
    CHECK(readResponseById(reader, 5, resp, notices));
    Sleep(80);

    CHECK(sendRpc(winshun::Json::Object {
        {"jsonrpc", "2.0"}, {"id", 6}, {"method", "query"},
        {"params", winshun::Json::Object {{"queryId", 3}, {"command", "restcue"}, {"trigger", "keyword"}, {"text", ""}}}
    }));
    CHECK(readResponseById(reader, 6, resp, notices));
    CHECK(resp["result"]["items"].toArray()[0]["title"].toString().find("已暂停") != std::string::npos);

    // 6. Out-of-range settingsChanged clamping & English locale switch
    CHECK(sendRpc(winshun::Json::Object {
        {"jsonrpc", "2.0"}, {"method", "settingsChanged"},
        {"params", winshun::Json::Object {
            {"settings", winshun::Json::Object {
                {"workMinutes", 99999}, {"restSeconds", 0}, {"opacity", 5}, {"forceRest", true}
            }}
        }}
    }));
    CHECK(sendRpc(winshun::Json::Object {
        {"jsonrpc", "2.0"}, {"method", "appearance"},
        {"params", winshun::Json::Object {{"locale", "en"}, {"theme", "dark"}}}
    }));
    Sleep(80);
    CHECK(sendRpc(winshun::Json::Object {
        {"jsonrpc", "2.0"}, {"id", 7}, {"method", "query"},
        {"params", winshun::Json::Object {{"queryId", 4}, {"command", "restcue"}, {"trigger", "keyword"}, {"text", ""}}}
    }));
    CHECK(readResponseById(reader, 7, resp, notices));
    const std::string sub = resp["result"]["items"].toArray()[0]["subtitle"].toString();
    CHECK(sub.find("1440 min") != std::string::npos);
    CHECK(sub.find("1 s") != std::string::npos);
    CHECK(sub.find("10%") != std::string::npos);
    CHECK(sub.find("Forced") != std::string::npos);

    // 7. Clean shutdown
    CHECK(sendRpc(winshun::Json::Object {{"jsonrpc", "2.0"}, {"id", 8}, {"method", "shutdown"}, {"params", winshun::Json::Object {}}}));
    CHECK(readResponseById(reader, 8, resp, notices));
    CHECK(WaitForSingleObject(pi.hProcess, 3000) == WAIT_OBJECT_0);
    DWORD exitCode = 99;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CHECK(exitCode == 0);

    CloseHandle(childInWr);
    CloseHandle(childOutRd);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    std::cout << "protocol_tests passed (" << notices.size() << " status notifications received)\n";
    return 0;
}
