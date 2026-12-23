// ============================================================================
//  platform/UpdateChecker.cpp — async GitHub Releases update checker (WinHTTP)
// ============================================================================
#include "PlatformCommon.h"
#include "overlay/OverlayApp.h"
#include <winhttp.h>
#include <thread>
#include <atomic>
#include <string>
#include <cstdio>
#include <sstream>
#include <tuple>

static std::atomic<bool> g_checkingUpdates{ false };

static std::tuple<int, int, int> ParseSemver(const std::string& raw)
{
    std::string s = raw;
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(s.begin());
    int maj = 0, min = 0, pat = 0;
    sscanf(s.c_str(), "%d.%d.%d", &maj, &min, &pat);
    return { maj, min, pat };
}

static std::string ExtractTagName(const std::string& json)
{
    const std::string key = "\"tag_name\"";
    size_t pos = json.find(key);
    if (pos == std::string::npos) return {};
    pos = json.find(':', pos + key.size());
    if (pos == std::string::npos) return {};
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return {};
    size_t end = json.find('"', pos + 1);
    if (end == std::string::npos) return {};
    return json.substr(pos + 1, end - pos - 1);
}

void OpenAmberPlayReleasesPage()
{
    ShellExecuteW(nullptr, L"open", L"https://github.com/ray2118-chaos/AmberPlay/releases/latest",
                  nullptr, nullptr, SW_SHOWNORMAL);
}

void CheckForAmberPlayUpdatesAsync(HWND notifyHwnd, ov::OverlayApp* app, const char* currentVersion)
{
    if (!app || g_checkingUpdates.exchange(true)) return;
    std::string curVer = currentVersion ? currentVersion : "1.0.0";

    std::thread([notifyHwnd, app, curVer]() {
        bool avail = false;
        std::string latestTag;
        std::string status = "Could not reach GitHub Releases.";

        HINTERNET hSession = WinHttpOpen(L"AmberPlay-UpdateChecker/1.0",
                                         WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                         WINHTTP_NO_PROXY_NAME,
                                         WINHTTP_NO_PROXY_BYPASS, 0);
        if (hSession)
        {
            WinHttpSetTimeouts(hSession, 4000, 4000, 5000, 5000);
            HINTERNET hConnect = WinHttpConnect(hSession, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
            if (hConnect)
            {
                HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET",
                                                    L"/repos/ray2118-chaos/AmberPlay/releases/latest",
                                                    nullptr, WINHTTP_NO_REFERER,
                                                    WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                    WINHTTP_FLAG_SECURE);
                if (hReq)
                {
                    const wchar_t* hdrs = L"Accept: application/vnd.github+json\r\n";
                    if (WinHttpSendRequest(hReq, hdrs, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                        WinHttpReceiveResponse(hReq, nullptr))
                    {
                        DWORD statusCode = 0, codeLen = sizeof(statusCode);
                        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &codeLen, WINHTTP_NO_HEADER_INDEX);
                        if (statusCode == 200)
                        {
                            std::string body;
                            DWORD dwAvail = 0;
                            while (WinHttpQueryDataAvailable(hReq, &dwAvail) && dwAvail > 0 && body.size() < 262144)
                            {
                                std::string chunk(dwAvail, '\0');
                                DWORD dwRead = 0;
                                if (!WinHttpReadData(hReq, &chunk[0], dwAvail, &dwRead) || dwRead == 0) break;
                                chunk.resize(dwRead);
                                body += chunk;
                            }
                            latestTag = ExtractTagName(body);
                            if (!latestTag.empty())
                            {
                                if (ParseSemver(latestTag) > ParseSemver(curVer))
                                {
                                    avail = true;
                                    status = "Update available: " + latestTag + " (current: v" + curVer + ")";
                                }
                                else
                                {
                                    status = "You're up to date (v" + curVer + ").";
                                }
                            }
                            else
                            {
                                status = "No published releases found.";
                            }
                        }
                        else if (statusCode == 404)
                        {
                            status = "No published releases found yet.";
                        }
                    }
                    WinHttpCloseHandle(hReq);
                }
                WinHttpCloseHandle(hConnect);
            }
            WinHttpCloseHandle(hSession);
        }

        app->SetUpdateCheckResult(avail, latestTag, status);
        if (avail)
            app->PostNotifyFromWorker(("Update available: " + latestTag).c_str(), ov::NotifIcon::Record);
        if (notifyHwnd)
            PostMessageW(notifyHwnd, WM_NULL, 0, 0);
        g_checkingUpdates.store(false);
    }).detach();
}
