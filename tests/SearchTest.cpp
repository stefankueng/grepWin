#include "stdafx.h"
#include "SearchDlg.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <map>
#include <set>

// globals the application sources expect, normally defined in grepWin.cpp
HINSTANCE    g_hInst = nullptr;
bool         bPortable = true; // use the (empty) ini instead of the user settings
CSimpleIni   g_iniFile;
std::wstring g_iniPath;
ULONGLONG    g_startTime     = 0;
HANDLE       hInitProtection = nullptr;

namespace
{
/// runs the real search of the search dialog, using a hidden window to receive the results
class CSearchRunner : public CSearchDlg
{
public:
    CSearchRunner()
        : CSearchDlg(nullptr)
    {
        struct
        {
            DLGTEMPLATE dlg;
            WORD        menu;
            WORD        windowClass;
            WORD        title;
        } dlgTemplate     = {};
        dlgTemplate.dlg.style = WS_POPUP;
        ShowModeless(GetModuleHandle(nullptr), &dlgTemplate.dlg, nullptr, false);
    }

    ~CSearchRunner() override
    {
        if (m_hwnd)
            DestroyWindow(m_hwnd);
    }

    std::map<std::wstring, CSearchInfo> results;

protected:
    LRESULT CALLBACK DlgFunc(HWND /*hwndDlg*/, UINT uMsg, WPARAM /*wParam*/, LPARAM lParam) override
    {
        if (uMsg == SEARCH_FOUND)
        {
            const auto* info = reinterpret_cast<const CSearchInfo*>(lParam);
            results.insert_or_assign(std::filesystem::path(info->filePath).filename().wstring(), *info);
        }
        return FALSE;
    }
};

std::filesystem::path FindTestData(const std::wstring& name)
{
    wchar_t modulePath[MAX_PATH] = {};
    GetModuleFileName(nullptr, modulePath, MAX_PATH);
    for (auto dir = std::filesystem::path(modulePath).parent_path(); dir != dir.root_path(); dir = dir.parent_path())
    {
        auto candidate = dir / L"testData" / name;
        if (std::filesystem::is_directory(candidate))
            return candidate;
    }
    return {};
}
} // namespace

TEST(Search, FindsOneCaseInsensitiveCyrillicMatchInEachFile)
{
    const auto testDir = FindTestData(L"test1");
    ASSERT_FALSE(testDir.empty()) << "testData\\test1 not found";

    std::set<std::wstring> files;
    for (const auto& entry : std::filesystem::directory_iterator(testDir))
        files.insert(entry.path().filename().wstring());
    ASSERT_FALSE(files.empty());

    CSearchRunner runner;
    ASSERT_NE(static_cast<HWND>(runner), nullptr);
    runner.SetSearchPath(testDir.wstring());
    runner.SetSearchString(L"\u043F\u0420\u0438\u0412\u0435\u0422"); // "пРиВеТ"
    runner.SetUseRegex(false);
    runner.SetCaseSensitive(false);
    runner.SetIncludeBinary(true); // the bin* files contain binary data
    runner.SetIncludeHidden(true);
    runner.SetIncludeSystem(true);
    runner.SetSize(static_cast<uint64_t>(-1), 0);
    runner.SearchThread();

    for (const auto& file : files)
    {
        SCOPED_TRACE(std::filesystem::path(file).string());
        const auto found = runner.results.find(file);
        if (found == runner.results.end())
        {
            ADD_FAILURE() << "no match found";
            continue;
        }
        EXPECT_EQ(found->second.matchCount, 1);
        EXPECT_TRUE(found->second.exception.empty());
    }
    EXPECT_EQ(runner.results.size(), files.size());
}

int wmain(int argc, wchar_t** argv)
{
    testing::InitGoogleTest(&argc, argv);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 1;
    const int result = RUN_ALL_TESTS();
    CoUninitialize();
    return result;
}
