#include "stdafx.h"
#include "SearchDlg.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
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

/// writes the content to a file, runs the real replace of the search dialog on it and returns the new content
std::string ReplaceInFile(const std::string& content, const std::wstring& search, const std::wstring& replace, bool binary)
{
    const auto testDir = std::filesystem::temp_directory_path() / L"grepWinTests";
    const auto path    = testDir / L"replace.txt";
    std::filesystem::create_directories(testDir);
    std::ofstream(path, std::ios::binary) << content;

    CSearchRunner runner;
    runner.SetSearchPath(testDir.wstring());
    runner.SetSearchString(search);
    runner.SetReplaceWith(replace);
    runner.SetReplace(true);
    runner.SetUseRegex(true);
    runner.SetBinary(binary);
    runner.SetSize(static_cast<uint64_t>(-1), 0);
    runner.SearchThread();

    std::string result;
    {
        std::ifstream file(path, std::ios::binary);
        result.assign(std::istreambuf_iterator<char>(file), {});
    }
    std::filesystem::remove_all(testDir);
    return result;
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

TEST(Replace, KeepsTheCharsAfterEmptyMatches)
{
    for (const bool binary : {false, true}) // text files and binary files are replaced by different functions
    {
        SCOPED_TRACE(binary ? "binary" : "text");
        EXPECT_EQ(ReplaceInFile("one\r\ntwo", L"^", L"> ", binary), "> one\r\n> two");
        EXPECT_EQ(ReplaceInFile("one\r\ntwo", L"$", L";", binary), "one;\r\ntwo;");
        EXPECT_EQ(ReplaceInFile("one\r\ntwo", L"(?=o)", L"-", binary), "-one\r\ntw-o");
    }
}

TEST(Replace, KeepsTheLastByteBehindUtf16Text)
{
    const std::string one("o\0n\0e\0\x07", 7);
    const std::string two("t\0w\0o\0\x07", 7);
    EXPECT_EQ(ReplaceInFile(one, L"one", L"two", true), two);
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
