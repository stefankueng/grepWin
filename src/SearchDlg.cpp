// grepWin - regex search and replace for Windows

// Copyright (C) 2007-2026 - Stefan Kueng

// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software Foundation,
// 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
//
#include "stdafx.h"
#include "SearchDlg.h"
#include "AboutDlg.h"
#include "BookmarksDlg.h"
#include "BrowseFolder.h"
#include "COMPtrs.h"
#include "DarkModeHelper.h"
#include "DebugOutput.h"
#include "DirFileEnum.h"
#include "DPIAware.h"
#include "DropFiles.h"
#include "Language.h"
#include "LineData.h"
#include "Monitor.h"
#include "MultiLineEditDlg.h"
#include "NameDlg.h"
#include "OnOutOfScope.h"
#include "PathUtils.h"
#include "PreserveChdir.h"
#include "RegexReplaceFormatter.h"
#include "RegexTestDlg.h"
#include "Registry.h"
#include "resource.h"
#include "ResString.h"
#include "SearchInfo.h"
#include "Settings.h"
#include "ShellContextMenu.h"
#include "SmartHandle.h"
#include "StringUtils.h"
#include "SysImageList.h"
#include "TempFile.h"
#include "TextFile.h"
#include "Theme.h"
#include "ThreadPool.h"
#include "UnicodeUtils.h"
#include "version.h"
#include "TextOffset.h"

#include <algorithm>
#include <Commdlg.h>
#include <format>
#include <fstream>
#include <iterator>
#include <numeric>
#include <ranges>
#include <string>
#include <utility>

#include "compact_enc_det/compact_enc_det.h"
#include "util/encodings/encodings.pb.h"
#include "util/languages/languages.pb.h"
#include <mlang.h>
#include <wrl/client.h>

#include <boost/regex.hpp>
#include <boost/iostreams/device/mapped_file.hpp>
#include <boost/filesystem/path.hpp>

#define GREPWIN_DATEBUFFER 100
#define LABELUPDATETIMER   10
#define FILTERTIMER        11
#define SEARCHBLOCKSIZE    (1 << 26) // 64MB

DWORD WINAPI     SearchThreadEntry(LPVOID lpParam);
extern HANDLE    hInitProtection;
extern ULONGLONG g_startTime;

namespace
{

constexpr auto SearchEditSubclassID = 4321;
std::wstring   g_utf8ReplaceWarningShownForSearchPath;

struct ICaseComp
{
    bool operator()(const std::string& lhs, const std::string& rhs) const
    {
        return _stricmp(lhs.c_str(), rhs.c_str()) < 0;
    }
};

static std::map<std::string, int, ICaseComp> encodings = {
    {"csISOLatin1 ", 28591},
    {"l1", 28591},
    {"latin3", 28593},
    {"csISOLatin3", 28593},
    {"iso-ir-109", 28593},
    {"l3", 28593},
    {"ISO-8859-13", 28603},
    {"ISO-8859-13", 28603},
    {"iso-celtic", 28604},
    {"latin8", 28604},
    {"ISO_8859-14", 28604},
    {"ISO-8859-14", 28604},
    {"18", 28604},
    {"iso-ir-199", 28604},
    {"Latin-9", 28605},
    {"ISO_8859-15", 28605},
    {"ISO-8859-15", 28605},
    {"IBM437", 437},
    {"cp437", 437},
    {"437", 437},
    {"csPC8CodePage437", 437},
    {"IBM720", 720},
    {"cp720", 720},
    {"oem720", 720},
    {"720", 720},
    {"IBM737", 737},
    {"cp737", 737},
    {"oem737", 737},
    {"737", 737},
    {"IBM775", 775},
    {"cp775", 775},
    {"oem775", 775},
    {"775", 775},
    {"IBM850", 850},
    {"cp850", 850},
    {"oem850", 850},
    {"850", 850},
    {"oem852", 852},
    {"852", 852},
    {"IBM855", 855},
    {"cp855", 855},
    {"oem855", 855},
    {"855", 855},
    {"csIBM855", 855},
    {"IBM857", 857},
    {"cp857", 857},
    {"oem857", 857},
    {"857", 857},
    {"IBM858", 858},
    {"cp858", 858},
    {"oem858", 858},
    {"858", 858},
    {"IBM860", 860},
    {"cp860", 860},
    {"oem860", 860},
    {"860", 860},
    {"IBM861", 861},
    {"cp861", 861},
    {"oem861", 861},
    {"861", 861},
    {"IBM862", 862},
    {"cp862", 862},
    {"oem862", 862},
    {"862", 862},
    {"IBM863", 863},
    {"cp863", 863},
    {"oem863", 863},
    {"863", 863},
    {"IBM865", 865},
    {"cp865", 865},
    {"oem865", 865},
    {"865", 865},
    {"oem866", 866},
    {"866", 866},
    {"IBM869", 869},
    {"cp869", 869},
    {"oem869", 869},
    {"869", 869},
    {"gb18030", 936},
    {"windows-949", 949},
    {"csEUCKR", 51949},
    {"tis-620", 874},
    {"x-mac-cyrillic", 10007},
    {"xmaccyrillic", 10007},
    {"koi8_u", 21866},
    {"koi8_r", 20866}};

// Theme-aware color helper
struct ThemeColors
{
    static COLORREF GetInvalidBorderColor(bool isDark)
    {
        return isDark ? RGB(200, 60, 60)  // Darker red for dark theme
                      : RGB(236, 93, 93); // Bright red for light theme
    }

    static COLORREF GetHighlightColor(bool isDark)
    {
        return isDark ? RGB(180, 180, 50) // Muted yellow for dark theme
                      : RGB(255, 255, 0); // Bright yellow for light theme
    }

    static BYTE GetHighlightAlpha(bool isDark)
    {
        return isDark ? 120 : 92; // More opaque in dark mode (47% vs 36%)
    }
};

// returns the number of bytes to search from the start of each file, 0 means the whole file
uint64_t GetSearchSizeLimit()
{
    constexpr uint64_t maxLimitKB = 1024 * 1024; // the start of the file is kept in memory
    const auto         limitKB    = bPortable ? _wtoi(g_iniFile.GetValue(L"settings", L"searchlimitkb", L"0"))
                                              : static_cast<int>(static_cast<DWORD>(CRegStdDWORD(L"Software\\grepWin\\searchlimitkb", 0)));
    if (limitKB <= 0)
        return 0;
    return (std::min)(static_cast<uint64_t>(limitKB), maxLimitKB) * 1024;
}

void drawRedEditBox(HWND hWnd, WPARAM wParam, bool isDark)
{
    // make the border of the edit control red in case
    // the regex is invalid
    HDC hdc = nullptr;
    if (wParam == NULLREGION)
        hdc = GetDC(hWnd);
    else
        hdc = GetDCEx(hWnd, reinterpret_cast<HRGN>(wParam), DCX_WINDOW | DCX_INTERSECTRGN);
    RECT rc = {};
    GetWindowRect(hWnd, &rc);
    MapWindowPoints(nullptr, hWnd, reinterpret_cast<LPPOINT>(&rc), 2);
    ::SetBkColor(hdc, ThemeColors::GetInvalidBorderColor(isDark));
    ::ExtTextOut(hdc, 0, 0, ETO_OPAQUE, &rc, nullptr, 0, nullptr);
    ReleaseDC(hWnd, hdc);
}

LRESULT CALLBACK SearchPathWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR /*uIdSubclass*/, DWORD_PTR dwRefData)
{
    switch (uMsg)
    {
        case WM_NCPAINT:
        {
            auto searchDlg = reinterpret_cast<CSearchDlg*>(dwRefData);
            if (!searchDlg->isSearchPathValid())
            {
                drawRedEditBox(hWnd, wParam, searchDlg->GetDarkModeState());
                return 0;
            }
        }
        default:
            break;
    }

    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK SearchEditWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR /*uIdSubclass*/, DWORD_PTR dwRefData)
{
    switch (uMsg)
    {
        case WM_NCPAINT:
        {
            auto searchDlg = reinterpret_cast<CSearchDlg*>(dwRefData);
            if (!searchDlg->isSearchValid())
            {
                drawRedEditBox(hWnd, wParam, searchDlg->GetDarkModeState());
                return 0;
            }
        }
        default:
            break;
    }

    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK ExcludeDirEditWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR /*uIdSubclass*/, DWORD_PTR dwRefData)
{
    switch (uMsg)
    {
        case WM_NCPAINT:
        {
            auto searchDlg = reinterpret_cast<CSearchDlg*>(dwRefData);
            if (!searchDlg->isExcludeDirsRegexValid())
            {
                drawRedEditBox(hWnd, wParam, searchDlg->GetDarkModeState());
                return 0;
            }
        }
        default:
            break;
    }

    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK FileNameMatchEditWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR /*uIdSubclass*/, DWORD_PTR dwRefData)
{
    switch (uMsg)
    {
        case WM_NCPAINT:
        {
            auto searchDlg = reinterpret_cast<CSearchDlg*>(dwRefData);
            if (!searchDlg->isFileNameMatchRegexValid())
            {
                drawRedEditBox(hWnd, wParam, searchDlg->GetDarkModeState());
                return 0;
            }
        }
        default:
            break;
    }

    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

void escapeForRegexEx(std::wstring& str, int type)
{
    const wchar_t* specialChar[17] = {
        // oringinal
        L"\\",
        // regex special chars, current and future
        L"^", L"$", L".", L"?", L"*", L"+", L"[", L"]", L"(", L")", L"{", L"}", L"|",
        // command line special chars
        L"\"", L" ", L"\t"};
    const wchar_t* specialEscaped[17] = {
        L"\\x5c",
        L"\\^", L"\\$", L"\\.", L"\\?", L"\\*", L"\\+", L"\\[", L"\\]", L"\\(", L"\\)", L"\\{", L"\\}", L"\\|",
        L"\\x22", L"\\x20", L"\\x09"};
    int count;
    switch (type)
    {
        case 1: // one line string as process argv
            count = _countof(specialChar);
            break;
        default: // regex safe as text
            count = 14;
            break;
    }
    for (int i = 0; i < count; ++i)
    {
        SearchReplace(str, specialChar[i], specialEscaped[i]);
    }
}

void escapeForReplaceText(std::wstring& str)
{
    const wchar_t* specialChar[6]    = {L"\\", L"$", L"(", L")", L"?", L","};
    const wchar_t* specialEscaped[6] = {L"\\x5c", L"\\$", L"\\(", L"\\)", L"\\?", L"\\,"};
    for (int i = 0; i < _countof(specialChar); ++i)
    {
        SearchReplace(str, specialChar[i], specialEscaped[i]);
    }
}

void removeGrepWinExtVariables(std::wstring& str)
{
    for (const auto& s : {L"${filepath}", L"${filename}", L"${fileext}"})
    {
        SearchReplace(str, s, L"");
    }
}

void replaceGrepWinFilePathVariables(std::wstring& str, const std::wstring& filePath)
{
    // those variables are for regex mode only
    std::wstring fullPath = filePath;
    escapeForRegexEx(fullPath, 0);

    std::wstring fileNameFull = fullPath.substr(fullPath.rfind(L"\\x5c") + 4);
    std::wstring filename;
    std::wstring fileExt;
    auto         dotPos = fileNameFull.find_last_of(L'.');
    if (dotPos != std::string::npos)
    {
        filename = fileNameFull.substr(0, dotPos - 1);
        if (fileNameFull.size() > dotPos)
        {
            fileExt = fileNameFull.substr(dotPos + 1);
        }
    }
    else
    {
        filename = fileNameFull;
    }
    SearchReplace(str, L"${filepath}", fullPath);
    SearchReplace(str, L"${filename}", filename);
    SearchReplace(str, L"${fileext}", fileExt);
}

bool isRegexValid(const std::wstring& searchString)
{
    bool bValid = true;
    try
    {
        boost::wregex expression = boost::wregex(searchString);
    }
    catch (const std::exception&)
    {
        bValid = false;
    }
    return bValid;
}

// collects the pieces of plain text found at the start of binary data
std::string ExtractTextPieces(const BYTE* buf, DWORD bufSize)
{
    constexpr DWORD  maxScanSize    = 2048;
    constexpr size_t minPieceLength = 6;

    std::string text;
    std::string piece;
    auto        addPiece = [&]() {
        if (piece.size() >= minPieceLength)
        {
            text += piece;
            // keeps the pieces from merging into words or multibyte chars
            text += '\n';
        }
        piece.clear();
    };

    const DWORD scanSize = min(bufSize, maxScanSize);
    for (DWORD i = 0; i < scanSize; ++i)
    {
        const BYTE c = buf[i];
        // bytes >= 0x80 are part of the text: they are what identifies the codepage
        if ((c >= 0x20 && c != 0x7F) || c == '\t' || c == '\r' || c == '\n')
            piece += static_cast<char>(c);
        else
            addPiece();
    }
    addPiece();
    return text;
}
} // namespace

// ReSharper disable once CppInconsistentNaming
UINT CSearchDlg::m_grepwinStartupmsg = RegisterWindowMessage(L"grepWin_StartupMessage");

CSearchDlg::CSearchDlg(HWND hParent)
    : m_hParent(hParent)
    , m_dwThreadRunning(FALSE)
    , m_cancelled(FALSE)
    , m_bBlockUpdate(false)
    , m_bookmarksDlg(nullptr)
    , m_patternRegexC(false)
    , m_excludeDirsPatternRegexC(false)
    , m_bUseRegex(false)
    , m_bUseRegexC(false)
    , m_bUseRegexForPaths(false)
    , m_bAllSize(false)
    , m_lSize(0)
    , m_sizeCmp(0)
    , m_bIncludeSystem(false)
    , m_bIncludeSystemC(false)
    , m_bIncludeHidden(false)
    , m_bIncludeHiddenC(false)
    , m_bIncludeSubfolders(false)
    , m_bIncludeSubfoldersC(false)
    , m_bIncludeSymLinks(false)
    , m_bIncludeSymLinksC(false)
    , m_bIncludeBinary(false)
    , m_bIncludeBinaryC(false)
    , m_bCreateBackup(false)
    , m_bCreateBackupC(false)
    , m_bCreateBackupInFolders(false)
    , m_bCreateBackupInFoldersC(false)
    , m_bKeepFileDate(false)
    , m_bKeepFileDateC(false)
    , m_bWholeWords(false)
    , m_bWholeWordsC(false)
    , m_bUTF8(false)
    , m_bUTF8C(false)
    , m_bForceBinary(false)
    , m_bCaseSensitive(false)
    , m_bCaseSensitiveC(false)
    , m_bDotMatchesNewline(false)
    , m_bDotMatchesNewlineC(false)
    , m_bNotSearch(false)
    , m_bCaptureSearch(false)
    , m_bSizeC(false)
    , m_endDialog(false)
    , m_executeImmediately(ExecuteAction::None)
    , m_dateLimit(0)
    , m_bDateLimitC(false)
    , m_date1({})
    , m_date2({})
    , m_bNoSaveSettings(false)
    , m_bReplace(false)
    , m_searchSizeLimit(0)
    , m_bConfirmationOnReplace(true)
    , m_showContent(false)
    , m_showContentSet(false)
    , m_totalItems(0)
    , m_searchedItems(0)
    , m_totalMatches(0)
    , m_selectedItems(0)
    , m_bAscending(true)
    , m_sortByLine(false)
    , m_hasSearchDir(false)
    , m_bSearchPathValid(false)
    , m_searchValidLength(0)
    , m_replaceValidLength(0)
    , m_bExcludeDirsRegexValid(true)
    , m_bFileNameMatchingRegexValid(true)
    , m_themeCallbackId(0)
    , m_isDarkMode(false)
    , m_pDropTarget(nullptr)
    , m_autoCompleteFilePatterns(bPortable ? &g_iniFile : nullptr)
    , m_autoCompleteExcludeDirsPatterns(bPortable ? &g_iniFile : nullptr)
    , m_autoCompleteSearchPatterns(bPortable ? &g_iniFile : nullptr)
    , m_autoCompleteReplacePatterns(bPortable ? &g_iniFile : nullptr)
    , m_autoCompleteSearchPaths(bPortable ? &g_iniFile : nullptr)
    , m_regUseRegex(L"Software\\grepWin\\UseRegex", 1)
    , m_regAllSize(L"Software\\grepWin\\AllSize")
    , m_regSize(L"Software\\grepWin\\Size", L"2000")
    , m_regSizeCombo(L"Software\\grepWin\\SizeCombo", 0)
    , m_regIncludeSystem(L"Software\\grepWin\\IncludeSystem")
    , m_regIncludeHidden(L"Software\\grepWin\\IncludeHidden")
    , m_regIncludeSubfolders(L"Software\\grepWin\\IncludeSubfolders", 1)
    , m_regIncludeSymLinks(L"Software\\grepWin\\IncludeSymLinks", 0)
    , m_regIncludeBinary(L"Software\\grepWin\\IncludeBinary", 1)
    , m_regCreateBackup(L"Software\\grepWin\\CreateBackup")
    , m_regKeepFileDate(L"Software\\grepWin\\KeepFileDate")
    , m_regWholeWords(L"Software\\grepWin\\WholeWords")
    , m_regUTF8(L"Software\\grepWin\\UTF8")
    , m_regBinary(L"Software\\grepWin\\Binary")
    , m_regCaseSensitive(L"Software\\grepWin\\CaseSensitive")
    , m_regDotMatchesNewline(L"Software\\grepWin\\DotMatchesNewline")
    , m_regUseRegexForPaths(L"Software\\grepWin\\UseFileMatchRegex")
    , m_regPattern(L"Software\\grepWin\\pattern")
    , m_regExcludeDirsPattern(L"Software\\grepWin\\ExcludeDirsPattern")
    , m_regSearchPath(L"Software\\grepWin\\searchpath")
    , m_regEditorCmd(L"Software\\grepWin\\editorcmd")
    , m_regBackupInFolder(L"Software\\grepWin\\backupinfolder", FALSE)
    , m_regDateLimit(L"Software\\grepWin\\DateLimit", 0)
    , m_regDate1Low(L"Software\\grepWin\\Date1Low", 0)
    , m_regDate1High(L"Software\\grepWin\\Date1High", 0)
    , m_regDate2Low(L"Software\\grepWin\\Date2Low", 0)
    , m_regDate2High(L"Software\\grepWin\\Date2High", 0)
    , m_regShowContent(L"Software\\grepWin\\ShowContent", 0)
{
    if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(m_pTaskbarList.GetAddressOf()))))
        m_pTaskbarList = nullptr;
    else if (m_pTaskbarList)
        m_pTaskbarList->HrInit();
}

CSearchDlg::~CSearchDlg()
{
}

void CSearchDlg::SetShowContent()
{
    m_showContent    = true;
    m_showContentSet = true;
}

bool CSearchDlg::isSearchPathValid() const
{
    return m_bSearchPathValid;
}

bool CSearchDlg::isSearchValid() const
{
    // 0 is allowed to count files
    return m_searchValidLength >= 0;
}

bool CSearchDlg::isExcludeDirsRegexValid() const
{
    return m_bExcludeDirsRegexValid;
}

bool CSearchDlg::isFileNameMatchRegexValid() const
{
    return m_bFileNameMatchingRegexValid;
}

bool CSearchDlg::GetDarkModeState() const
{
    return m_isDarkMode;
}

void CSearchDlg::SetSearchModeUI(bool isTextMode)
{
    DialogEnableWindow(IDC_WHOLEWORDS, isTextMode);
    DialogEnableWindow(IDC_TESTREGEX, !isTextMode);
}

LRESULT CSearchDlg::DlgFunc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == m_grepwinStartupmsg)
    {
        if ((GetTickCount64() - 4000) < g_startTime)
        {
            if (wParam == 0)
                g_startTime = GetTickCount64();
            return TRUE;
        }
        if (wParam == 0)
            g_startTime = GetTickCount64();
        return FALSE;
    }
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            SHAutoComplete(GetDlgItem(*this, IDC_SEARCHPATH), SHACF_FILESYSTEM | SHACF_AUTOSUGGEST_FORCE_ON);

            m_autoCompleteFilePatterns.Load(L"Software\\grepWin\\History", L"FilePattern");
            m_autoCompleteFilePatterns.Init(GetDlgItem(hwndDlg, IDC_PATTERN));
            m_autoCompleteExcludeDirsPatterns.Load(L"Software\\grepWin\\History", L"ExcludeDirsPattern");
            m_autoCompleteExcludeDirsPatterns.Init(GetDlgItem(hwndDlg, IDC_EXCLUDEDIRSPATTERN));
            m_autoCompleteSearchPatterns.Load(L"Software\\grepWin\\History", L"SearchPattern");
            m_autoCompleteSearchPatterns.Init(GetDlgItem(hwndDlg, IDC_SEARCHTEXT));
            m_autoCompleteReplacePatterns.Load(L"Software\\grepWin\\History", L"ReplacePattern");
            m_autoCompleteReplacePatterns.Init(GetDlgItem(hwndDlg, IDC_REPLACETEXT));
            m_autoCompleteSearchPaths.Load(L"Software\\grepWin\\History", L"SearchPaths");
            m_autoCompleteSearchPaths.Init(GetDlgItem(hwndDlg, IDC_SEARCHPATH));

            m_themeCallbackId = CTheme::Instance().RegisterThemeChangeCallback(
                [this]() {
                    auto bDark   = CTheme::Instance().IsDarkTheme();
                    m_isDarkMode = bDark; // Store dark mode state
                    DarkModeHelper::Instance().AllowDarkModeForApp(bDark);
                    CTheme::Instance().SetThemeForDialog(*this, bDark);
                    DarkModeHelper::Instance().AllowDarkModeForWindow(GetToolTipHWND(), bDark);
                    DarkModeHelper::Instance().RefreshTitleBarThemeColor(*this, bDark);

                    // Update size grip for theme
                    m_resizer.UseSizeGrip(!bDark);

                    // Reapply Mica backdrop (it adapts to theme automatically)
                    DarkModeHelper::ApplyMicaBackdrop(*this);

                    // Force redraw to update colors
                    InvalidateRect(*this, nullptr, TRUE);
                });
            auto bDark   = CTheme::Instance().IsDarkTheme();
            m_isDarkMode = bDark; // Initialize dark mode state
            if (bDark)
                DarkModeHelper::Instance().AllowDarkModeForApp(bDark);
            CTheme::Instance().SetThemeForDialog(*this, CTheme::Instance().IsDarkTheme());
            DarkModeHelper::Instance().AllowDarkModeForWindow(GetToolTipHWND(), bDark);
            if (!bDark)
                DarkModeHelper::Instance().AllowDarkModeForApp(bDark);
            SetWindowTheme(GetToolTipHWND(), L"Explorer", nullptr);

            CLanguage::Instance().TranslateWindow(*this);
            AddToolTip(IDC_NEWINSTANCE, TranslatedString(hResource, IDS_NEWINSTANCE_TT).c_str());
            AddToolTip(IDC_PATTERN, TranslatedString(hResource, IDS_PATTERN_TT).c_str());
            AddToolTip(IDC_EXCLUDEDIRSPATTERN, TranslatedString(hResource, IDS_EXCLUDEDIR_TT).c_str());
            AddToolTip(IDC_SEARCHPATH, TranslatedString(hResource, IDS_SEARCHPATH_TT).c_str());
            AddToolTip(IDC_DOTMATCHNEWLINE, TranslatedString(hResource, IDS_DOTMATCHNEWLINE_TT).c_str());
            AddToolTip(IDC_SEARCHTEXT, TranslatedString(hResource, IDS_SEARCHTEXT_TT).c_str());
            AddToolTip(IDC_EDITMULTILINE1, TranslatedString(hResource, IDS_EDITMULTILINE_TT).c_str());
            AddToolTip(IDC_EDITMULTILINE2, TranslatedString(hResource, IDS_EDITMULTILINE_TT).c_str());
            AddToolTip(IDC_EXPORT, TranslatedString(hResource, IDS_EXPORT_TT).c_str());
            AddToolTip(IDC_SEARCHPATHMULTILINEEDIT, TranslatedString(hResource, IDS_EDITMULTILINE_TT).c_str());
            AddToolTip(IDOK, TranslatedString(hResource, IDS_SHIFT_NOTSEARCH).c_str());
            AddToolTip(IDC_PATHMRU, TranslatedString(hResource, IDS_OPEN_MRU).c_str());
            AddToolTip(IDC_EXCLUDEDIRMRU, TranslatedString(hResource, IDS_OPEN_MRU).c_str());
            AddToolTip(IDC_PATTERNMRU, TranslatedString(hResource, IDS_OPEN_MRU).c_str());
            AddToolTip(IDC_REPLACETEXT, LPSTR_TEXTCALLBACK);

            SendMessage(GetDlgItem(*this, IDC_FILTER), EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(TranslatedString(hResource, IDS_FILTER_CUE).c_str()));

            SetWindowSubclass(GetDlgItem(*this, IDC_SEARCHPATH), SearchPathWndProc, SearchEditSubclassID, reinterpret_cast<DWORD_PTR>(this));
            SetWindowSubclass(GetDlgItem(*this, IDC_SEARCHTEXT), SearchEditWndProc, SearchEditSubclassID, reinterpret_cast<DWORD_PTR>(this));
            SetWindowSubclass(GetDlgItem(*this, IDC_EXCLUDEDIRSPATTERN), ExcludeDirEditWndProc, SearchEditSubclassID, reinterpret_cast<DWORD_PTR>(this));
            SetWindowSubclass(GetDlgItem(*this, IDC_PATTERN), FileNameMatchEditWndProc, SearchEditSubclassID, reinterpret_cast<DWORD_PTR>(this));

            // initialize the controls

            // the path edit control should work as a drop target for files and folders
            HWND hSearchPath = GetDlgItem(hwndDlg, IDC_SEARCHPATH);
            m_pDropTarget    = std::make_unique<CFileDropTarget>(hSearchPath);
            RegisterDragDrop(hSearchPath, m_pDropTarget.get());
            // create the supported formats:
            FORMATETC ftEtc = {};
            ftEtc.cfFormat  = CF_TEXT;
            ftEtc.dwAspect  = DVASPECT_CONTENT;
            ftEtc.lindex    = -1;
            ftEtc.tymed     = TYMED_HGLOBAL;
            m_pDropTarget->AddSuportedFormat(ftEtc);
            ftEtc.cfFormat = CF_HDROP;
            m_pDropTarget->AddSuportedFormat(ftEtc);
            m_pDropTarget->SetMultipathConcatenate('|');

            m_editFilePatterns.Subclass(hwndDlg, IDC_PATTERN);
            m_editExcludeDirsPatterns.Subclass(hwndDlg, IDC_EXCLUDEDIRSPATTERN);
            m_editSearchPatterns.Subclass(hwndDlg, IDC_SEARCHTEXT);
            m_editReplacePatterns.Subclass(hwndDlg, IDC_REPLACETEXT);
            m_editSearchPaths.Subclass(hwndDlg, IDC_SEARCHPATH);
            m_editFilter.Subclass(hwndDlg, IDC_FILTER);

            // add an "About" entry to the system menu
            HMENU hSysMenu = GetSystemMenu(hwndDlg, FALSE);
            if (hSysMenu)
            {
                int menuItemsCount = GetMenuItemCount(hSysMenu);
                if (menuItemsCount > 2)
                {
                    InsertMenu(hSysMenu, menuItemsCount - 2, MF_STRING | MF_BYPOSITION, ID_ABOUTBOX, TranslatedString(hResource, IDS_ABOUT).c_str());
                    InsertMenu(hSysMenu, menuItemsCount - 2, MF_STRING | MF_BYPOSITION, ID_CLONE, TranslatedString(hResource, IDS_CLONE).c_str());
                    InsertMenu(hSysMenu, menuItemsCount - 2, MF_SEPARATOR | MF_BYPOSITION, NULL, nullptr);
                }
                else
                {
                    AppendMenu(hSysMenu, MF_SEPARATOR, NULL, nullptr);
                    AppendMenu(hSysMenu, MF_STRING, ID_CLONE, TranslatedString(hResource, IDS_CLONE).c_str());
                    AppendMenu(hSysMenu, MF_STRING, ID_ABOUTBOX, TranslatedString(hResource, IDS_ABOUT).c_str());
                }
            }

            wchar_t buf[MAX_PATH] = {};
            if (m_bSizeC && (m_lSize != static_cast<uint64_t>(-1)))
            {
                swprintf_s(buf, _countof(buf), L"%I64u", m_lSize);
                SetDlgItemText(hwndDlg, IDC_SIZEEDIT, buf);
            }
            else
            {
                uint64_t s = _wtoll(std::wstring(m_regSize).c_str());
                if (bPortable)
                    s = _wtoi(g_iniFile.GetValue(L"global", L"size", L"2000"));
                swprintf_s(buf, _countof(buf), L"%I64u", s);
                SetDlgItemText(hwndDlg, IDC_SIZEEDIT, buf);
            }

            SendDlgItemMessage(hwndDlg, IDC_SIZECOMBO, CB_INSERTSTRING, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(static_cast<LPCWSTR>(TranslatedString(hResource, IDS_LESSTHAN).c_str())));
            SendDlgItemMessage(hwndDlg, IDC_SIZECOMBO, CB_INSERTSTRING, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(static_cast<LPCWSTR>(TranslatedString(hResource, IDS_EQUALTO).c_str())));
            SendDlgItemMessage(hwndDlg, IDC_SIZECOMBO, CB_INSERTSTRING, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(static_cast<LPCWSTR>(TranslatedString(hResource, IDS_GREATERTHAN).c_str())));
            if (!m_bIncludeSubfoldersC)
                m_bIncludeSubfolders = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"IncludeSubfolders", L"1")) : !!static_cast<DWORD>(m_regIncludeSubfolders);
            if (!m_bIncludeSymLinksC)
                m_bIncludeSymLinks = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"IncludeSymLinks", L"0")) : !!static_cast<DWORD>(m_regIncludeSymLinks);
            if (!m_bIncludeSystemC)
                m_bIncludeSystem = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"IncludeSystem", L"1")) : !!static_cast<DWORD>(m_regIncludeSystem);
            if (!m_bIncludeHiddenC)
                m_bIncludeHidden = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"IncludeHidden", L"0")) : !!static_cast<DWORD>(m_regIncludeHidden);
            if (!m_bIncludeBinaryC)
                m_bIncludeBinary = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"IncludeBinary", L"0")) : !!static_cast<DWORD>(m_regIncludeBinary);
            if (!m_bCaseSensitiveC)
                m_bCaseSensitive = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"CaseSensitive", L"0")) : !!static_cast<DWORD>(m_regCaseSensitive);
            if (!m_bDotMatchesNewlineC)
                m_bDotMatchesNewline = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"DotMatchesNewline", L"0")) : !!static_cast<DWORD>(m_regDotMatchesNewline);
            if (!m_bCreateBackupC)
                m_bCreateBackup = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"CreateBackup", L"0")) : !!static_cast<DWORD>(m_regCreateBackup);
            if (!m_bKeepFileDateC)
                m_bKeepFileDate = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"KeepFileDate", L"0")) : !!static_cast<DWORD>(m_regKeepFileDate);
            if (!m_bWholeWordsC)
                m_bWholeWords = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"WholeWords", L"0")) : !!static_cast<DWORD>(m_regWholeWords);
            if (!m_bUTF8C)
            {
                m_bUTF8        = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"UTF8", L"0")) : !!static_cast<DWORD>(m_regUTF8);
                m_bForceBinary = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"Binary", L"0")) : !!static_cast<DWORD>(m_regBinary);
            }
            if (!m_bDotMatchesNewlineC)
                m_bDotMatchesNewline = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"DotMatchesNewline", L"0")) : !!static_cast<DWORD>(m_regDotMatchesNewline);
            if (!m_bSizeC)
            {
                m_bAllSize = bPortable ? !!_wtoi(g_iniFile.GetValue(L"global", L"AllSize", L"0")) : !!static_cast<DWORD>(m_regAllSize);
                m_sizeCmp  = bPortable ? _wtoi(g_iniFile.GetValue(L"global", L"SizeCombo", L"0")) : static_cast<int>(static_cast<DWORD>(m_regSizeCombo));
            }
            if (!m_bDateLimitC)
            {
                m_dateLimit            = bPortable ? _wtoi(g_iniFile.GetValue(L"global", L"DateLimit", L"0")) : static_cast<int>(static_cast<DWORD>(m_regDateLimit));
                m_date1.dwLowDateTime  = bPortable ? wcstoul(g_iniFile.GetValue(L"global", L"Date1Low", L"0"), nullptr, 10) : static_cast<DWORD>(m_regDate1Low);
                m_date1.dwHighDateTime = bPortable ? wcstoul(g_iniFile.GetValue(L"global", L"Date1High", L"0"), nullptr, 10) : static_cast<DWORD>(m_regDate1High);
                m_date2.dwLowDateTime  = bPortable ? wcstoul(g_iniFile.GetValue(L"global", L"Date2Low", L"0"), nullptr, 10) : static_cast<DWORD>(m_regDate2Low);
                m_date2.dwHighDateTime = bPortable ? wcstoul(g_iniFile.GetValue(L"global", L"Date2High", L"0"), nullptr, 10) : static_cast<DWORD>(m_regDate2High);
            }
            else if (m_date1.dwHighDateTime == 0 && m_date1.dwLowDateTime == 0)
            {
                // use the current date as default
                SYSTEMTIME st{};
                FILETIME   ft{};
                GetSystemTime(&st);
                SystemTimeToFileTime(&st, &ft);
                m_date1 = ft;
                m_date2 = ft;
            }

            SendDlgItemMessage(hwndDlg, IDC_SIZECOMBO, CB_SETCURSEL, m_sizeCmp, 0);

            SendDlgItemMessage(hwndDlg, IDC_INCLUDESUBFOLDERS, BM_SETCHECK, m_bIncludeSubfolders ? BST_CHECKED : BST_UNCHECKED, 0);
            SendDlgItemMessage(hwndDlg, IDC_INCLUDESYMLINK, BM_SETCHECK, m_bIncludeSymLinks ? BST_CHECKED : BST_UNCHECKED, 0);
            SendDlgItemMessage(hwndDlg, IDC_CREATEBACKUP, BM_SETCHECK, m_bCreateBackup ? BST_CHECKED : BST_UNCHECKED, 0);
            SendDlgItemMessage(hwndDlg, IDC_KEEPFILEDATECHECK, BM_SETCHECK, m_bKeepFileDate ? BST_CHECKED : BST_UNCHECKED, 0);
            SendDlgItemMessage(hwndDlg, IDC_UTF8, BM_SETCHECK, m_bUTF8 ? BST_CHECKED : BST_UNCHECKED, 0);
            SendDlgItemMessage(hwndDlg, IDC_BINARY, BM_SETCHECK, m_bForceBinary ? BST_CHECKED : BST_UNCHECKED, 0);
            SendDlgItemMessage(hwndDlg, IDC_INCLUDESYSTEM, BM_SETCHECK, m_bIncludeSystem ? BST_CHECKED : BST_UNCHECKED, 0);
            SendDlgItemMessage(hwndDlg, IDC_INCLUDEHIDDEN, BM_SETCHECK, m_bIncludeHidden ? BST_CHECKED : BST_UNCHECKED, 0);
            SendDlgItemMessage(hwndDlg, IDC_INCLUDEBINARY, BM_SETCHECK, m_bIncludeBinary ? BST_CHECKED : BST_UNCHECKED, 0);
            SendDlgItemMessage(hwndDlg, IDC_CASE_SENSITIVE, BM_SETCHECK, m_bCaseSensitive ? BST_CHECKED : BST_UNCHECKED, 0);
            SendDlgItemMessage(hwndDlg, IDC_DOTMATCHNEWLINE, BM_SETCHECK, m_bDotMatchesNewline ? BST_CHECKED : BST_UNCHECKED, 0);

            CheckRadioButton(hwndDlg, IDC_REGEXRADIO, IDC_TEXTRADIO, (bPortable ? _wtoi(g_iniFile.GetValue(L"global", L"UseRegex", L"0")) : static_cast<DWORD>(m_regUseRegex)) ? IDC_REGEXRADIO : IDC_TEXTRADIO);
            CheckRadioButton(hwndDlg, IDC_ALLSIZERADIO, IDC_SIZERADIO, m_bAllSize ? IDC_ALLSIZERADIO : IDC_SIZERADIO);
            SendDlgItemMessage(hwndDlg, IDC_WHOLEWORDS, BM_SETCHECK, m_bWholeWords ? BST_CHECKED : BST_UNCHECKED, 0);
            if (!m_searchString.empty() || m_bUseRegexC)
                CheckRadioButton(*this, IDC_REGEXRADIO, IDC_TEXTRADIO, m_bUseRegex ? IDC_REGEXRADIO : IDC_TEXTRADIO);

            bool isTextMode = IsDlgButtonChecked(*this, IDC_TEXTRADIO);
            SetSearchModeUI(isTextMode);

            ::SetDlgItemText(*this, IDOK, TranslatedString(hResource, IDS_SEARCH).c_str());
            if (!m_showContentSet)
            {
                if (bPortable)
                {
                    m_showContent = _wtoi(g_iniFile.GetValue(L"global", L"showcontent", L"0")) != 0;
                }
                else
                {
                    m_showContent = static_cast<DWORD>(m_regShowContent) != 0;
                }
            }
            CheckRadioButton(*this, IDC_RESULTFILES, IDC_RESULTCONTENT, m_showContent ? IDC_RESULTCONTENT : IDC_RESULTFILES);

            CheckRadioButton(hwndDlg, IDC_RADIO_DATE_ALL, IDC_RADIO_DATE_BETWEEN, m_dateLimit + IDC_RADIO_DATE_ALL);
            SYSTEMTIME sysTime{};
            auto       hTime1 = GetDlgItem(hwndDlg, IDC_DATEPICK1);
            FileTimeToSystemTime(&m_date1, &sysTime);
            DateTime_SetSystemtime(hTime1, GDT_VALID, &sysTime);
            auto hTime2 = GetDlgItem(hwndDlg, IDC_DATEPICK2);
            FileTimeToSystemTime(&m_date2, &sysTime);
            DateTime_SetSystemtime(hTime2, GDT_VALID, &sysTime);
            ShowWindow(GetDlgItem(*this, IDC_DATEPICK2), (m_dateLimit == IDC_RADIO_DATE_BETWEEN - IDC_RADIO_DATE_ALL) ? SW_SHOW : SW_HIDE);
            ShowWindow(GetDlgItem(*this, IDC_DATEPICK1), (m_dateLimit != 0) ? SW_SHOW : SW_HIDE);

            // Set search path at last to trigger testing properties of others that it controls
            if (m_patternRegex.empty() && !m_patternRegexC)
            {
                if (bPortable)
                {
                    m_patternRegex      = g_iniFile.GetValue(L"global", L"pattern", L"");
                    m_bUseRegexForPaths = !!_wtoi(g_iniFile.GetValue(L"global", L"UseFileMatchRegex", L""));
                }
                else
                {
                    m_patternRegex      = std::wstring(m_regPattern);
                    m_bUseRegexForPaths = !!static_cast<DWORD>(m_regUseRegexForPaths);
                }
            }
            if (m_excludeDirsPatternRegex.empty() && !m_excludeDirsPatternRegexC)
            {
                if (bPortable)
                    m_excludeDirsPatternRegex = g_iniFile.GetValue(L"global", L"ExcludeDirsPattern", L"");
                else
                    m_excludeDirsPatternRegex = std::wstring(m_regExcludeDirsPattern);
            }
            if (m_searchPath.empty())
            {
                if (bPortable)
                    m_searchPath = g_iniFile.GetValue(L"global", L"searchpath", L"");
                else
                    m_searchPath = std::wstring(m_regSearchPath);
            }
            else
            {
                // expand a possible 'short' path
                DWORD ret = 0;
                ret       = ::GetLongPathName(m_searchPath.c_str(), nullptr, 0);
                if (ret)
                {
                    auto pathBuf = std::make_unique<wchar_t[]>(ret + 2LL);
                    ret          = ::GetLongPathName(m_searchPath.c_str(), pathBuf.get(), ret + 1);
                    m_searchPath = std::wstring(pathBuf.get(), ret);
                }
            }
            SetDlgItemText(hwndDlg, IDC_PATTERN, m_patternRegex.c_str());
            SetDlgItemText(hwndDlg, IDC_EXCLUDEDIRSPATTERN, m_excludeDirsPatternRegex.c_str());
            CheckRadioButton(hwndDlg, IDC_FILEPATTERNREGEX, IDC_FILEPATTERNTEXT, m_bUseRegexForPaths ? IDC_FILEPATTERNREGEX : IDC_FILEPATTERNTEXT);
            SetDlgItemText(hwndDlg, IDC_SEARCHTEXT, m_searchString.c_str());
            SetDlgItemText(hwndDlg, IDC_SEARCHPATH, m_searchPath.c_str());
            // trigger setting replace button state
            SetDlgItemText(hwndDlg, IDC_REPLACETEXT, m_replaceString.c_str());

            SetFocus(GetDlgItem(hwndDlg, IDC_SEARCHTEXT));

            AdjustControlSize(IDC_UTF8);
            AdjustControlSize(IDC_REGEXRADIO);
            AdjustControlSize(IDC_TEXTRADIO);
            AdjustControlSize(IDC_WHOLEWORDS);
            AdjustControlSize(IDC_CASE_SENSITIVE);
            AdjustControlSize(IDC_DOTMATCHNEWLINE);
            AdjustControlSize(IDC_CREATEBACKUP);
            AdjustControlSize(IDC_UTF8);
            AdjustControlSize(IDC_BINARY);
            AdjustControlSize(IDC_KEEPFILEDATECHECK);
            AdjustControlSize(IDC_ALLSIZERADIO);
            AdjustControlSize(IDC_RADIO_DATE_ALL);
            AdjustControlSize(IDC_SIZERADIO);
            AdjustControlSize(IDC_RADIO_DATE_NEWER);
            AdjustControlSize(IDC_INCLUDESYSTEM);
            AdjustControlSize(IDC_INCLUDEHIDDEN);
            AdjustControlSize(IDC_RADIO_DATE_OLDER);
            AdjustControlSize(IDC_INCLUDESUBFOLDERS);
            AdjustControlSize(IDC_INCLUDESYMLINK);
            AdjustControlSize(IDC_INCLUDEBINARY);
            AdjustControlSize(IDC_RADIO_DATE_BETWEEN);
            AdjustControlSize(IDC_FILEPATTERNREGEX);
            AdjustControlSize(IDC_FILEPATTERNTEXT);
            AdjustControlSize(IDC_RESULTFILES);
            AdjustControlSize(IDC_RESULTCONTENT);

            m_resizer.Init(hwndDlg);
            m_resizer.UseSizeGrip(!m_isDarkMode);
            m_resizer.AddControl(hwndDlg, IDC_HELPLABEL, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_ABOUTLINK, RESIZER_TOPRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_GROUPSEARCHIN, RESIZER_TOPLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_PATHMRU, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_SEARCHPATH, RESIZER_TOPLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_NEWINSTANCE, RESIZER_TOPRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_SEARCHPATHMULTILINEEDIT, RESIZER_TOPRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_SEARCHPATHBROWSE, RESIZER_TOPRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_GROUPSEARCHFOR, RESIZER_TOPLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_REGEXRADIO, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_TEXTRADIO, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_WHOLEWORDS, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_SEARCHFORLABEL, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_SEARCHTEXT, RESIZER_TOPLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_EDITMULTILINE1, RESIZER_TOPRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_REPLACEWITHLABEL, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_REPLACETEXT, RESIZER_TOPLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_EDITMULTILINE2, RESIZER_TOPRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_CASE_SENSITIVE, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_DOTMATCHNEWLINE, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_REGEXOKLABEL, RESIZER_TOPRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_CREATEBACKUP, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_KEEPFILEDATECHECK, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_UTF8, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_BINARY, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_TESTREGEX, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_ADDTOBOOKMARKS, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_BOOKMARKS, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_UPDATELINK, RESIZER_TOPRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_GROUPLIMITSEARCH, RESIZER_TOPLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_ALLSIZERADIO, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_SIZERADIO, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_SIZECOMBO, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_SIZEEDIT, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_KBTEXT, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_RADIO_DATE_ALL, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_RADIO_DATE_NEWER, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_RADIO_DATE_OLDER, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_RADIO_DATE_BETWEEN, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_DATEPICK1, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_DATEPICK2, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_INCLUDESYSTEM, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_INCLUDEHIDDEN, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_INCLUDESUBFOLDERS, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_INCLUDESYMLINK, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_INCLUDEBINARY, RESIZER_TOPLEFT);

            m_resizer.AddControl(hwndDlg, IDC_PATTERNLABEL, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_PATTERN, RESIZER_TOPLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_PATTERNMRU, RESIZER_TOPRIGHT);

            m_resizer.AddControl(hwndDlg, IDC_EXCLUDE_DIRS_PATTERNLABEL, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_EXCLUDEDIRSPATTERN, RESIZER_TOPLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_EXCLUDEDIRMRU, RESIZER_TOPRIGHT);

            m_resizer.AddControl(hwndDlg, IDC_FILEPATTERNREGEX, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_FILEPATTERNTEXT, RESIZER_TOPLEFT);

            m_resizer.AddControl(hwndDlg, IDC_SETTINGSBUTTON, RESIZER_TOPLEFT);
            m_resizer.AddControl(hwndDlg, IDC_FILTER, RESIZER_TOPLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_PROGRESS, RESIZER_TOPLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_REPLACE, RESIZER_TOPRIGHT);
            m_resizer.AddControl(hwndDlg, IDOK, RESIZER_TOPRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_GROUPSEARCHRESULTS, RESIZER_TOPLEFTBOTTOMRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_RESULTLIST, RESIZER_TOPLEFTBOTTOMRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_SEARCHINFOLABEL, RESIZER_BOTTOMLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_EXPORT, RESIZER_BOTTOMRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_RESULTFILES, RESIZER_BOTTOMRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_RESULTCONTENT, RESIZER_BOTTOMRIGHT);

            InitDialog(hwndDlg, IDI_GREPWIN);

            // Apply Windows 11 Mica backdrop effect
            DarkModeHelper::ApplyMicaBackdrop(*this);

            WINDOWPLACEMENT wpl       = {};
            DWORD           size      = sizeof(wpl);
            std::wstring    winPosKey = L"windowpos_" + GetMonitorSetupHash();
            if (bPortable)
            {
                std::wstring sPos = g_iniFile.GetValue(L"global", winPosKey.c_str(), L"");

                if (!sPos.empty())
                {
                    auto read  = swscanf_s(sPos.c_str(), L"%d;%d;%d;%d;%d;%d;%d;%d;%d;%d",
                                           &wpl.flags, &wpl.showCmd,
                                           &wpl.ptMinPosition.x, &wpl.ptMinPosition.y,
                                           &wpl.ptMaxPosition.x, &wpl.ptMaxPosition.y,
                                           &wpl.rcNormalPosition.left, &wpl.rcNormalPosition.top,
                                           &wpl.rcNormalPosition.right, &wpl.rcNormalPosition.bottom);
                    wpl.length = sizeof(wpl);
                    if (read == 10)
                        SetWindowPlacement(*this, &wpl);
                    else
                        ShowWindow(*this, SW_SHOW);
                }
                else
                    ShowWindow(*this, SW_SHOW);
            }
            else
            {
                if (SHGetValue(HKEY_CURRENT_USER, L"Software\\grepWin", winPosKey.c_str(), REG_NONE, &wpl, &size) == ERROR_SUCCESS)
                    SetWindowPlacement(*this, &wpl);
                else
                    ShowWindow(*this, SW_SHOW);
            }
            InitResultList();

            bool doCheck = true;
            if (bPortable)
                doCheck = !!_wtoi(g_iniFile.GetValue(L"global", L"CheckForUpdates", L"1"));
            else
                doCheck = !!static_cast<DWORD>(CRegStdDWORD(L"Software\\grepWin\\CheckForUpdates", 1));
            if (doCheck)
            {
                m_updateCheckThread = std::move(std::thread([&]() { CheckForUpdates(); }));
                ShowUpdateAvailable();
            }

            if (hInitProtection)
                CloseHandle(hInitProtection);
            hInitProtection = nullptr;

            switch (m_executeImmediately)
            {
                case ExecuteAction::Search:
                    DoCommand(IDOK, 0);
                    break;
                case ExecuteAction::Replace:
                    DoCommand(IDC_REPLACE, 0);
                    break;
                case ExecuteAction::Capture:
                    DoCommand(IDC_CAPTURESEARCH, 0);
                    break;
                case ExecuteAction::None:
                default:
                    break;
            }
            std::locale::global(std::locale(""));
        }
            return FALSE;
        case WM_CLOSE:
        {
            if (m_updateCheckThread.joinable())
                m_updateCheckThread.join();
            if (m_dwThreadRunning)
                m_cancelled = true;
            else
            {
                SaveSettings();
                if (!m_bNoSaveSettings)
                {
                    m_autoCompleteFilePatterns.Save();
                    m_autoCompleteExcludeDirsPatterns.Save();
                    m_autoCompleteSearchPatterns.Save();
                    m_autoCompleteReplacePatterns.Save();
                    m_autoCompleteSearchPaths.Save();
                }
                EndDialog(*this, IDCANCEL);
            }
        }
        break;
        case WM_DESTROY:
            RemoveWindowSubclass(*this, SearchEditWndProc, SearchEditSubclassID);
            CTheme::Instance().RemoveRegisteredCallback(m_themeCallbackId);
            break;
        case WM_COMMAND:
            return DoCommand(LOWORD(wParam), HIWORD(wParam));
        case WM_CONTEXTMENU:
        {
            ShowContextMenu(reinterpret_cast<HWND>(wParam), GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        break;
        case WM_NOTIFY:
        {
            if (reinterpret_cast<LPNMHDR>(lParam)->code == TTN_GETDISPINFO)
            {
                auto lpnmtdi           = reinterpret_cast<LPNMTTDISPINFOW>(lParam);
                auto buf               = GetDlgItemText(IDC_REPLACETEXT);
                m_toolTipReplaceString = ExpandString(buf.get());
                lpnmtdi->lpszText      = m_toolTipReplaceString.data();
            }
            switch (wParam)
            {
                case IDC_RESULTLIST:
                {
                    if (reinterpret_cast<LPNMHDR>(lParam)->code == NM_CUSTOMDRAW && !m_bCaptureSearch)
                    {
                        return ColorizeMatchResultProc(reinterpret_cast<LPNMLVCUSTOMDRAW>(lParam));
                    }
                    return DoListNotify(reinterpret_cast<LPNMITEMACTIVATE>(lParam));
                }
                case IDOK:
                case IDC_REPLACE:
                    switch (reinterpret_cast<LPNMHDR>(lParam)->code)
                    {
                        case BCN_DROPDOWN:
                        {
                            const NMBCDROPDOWN* pDropDown = reinterpret_cast<NMBCDROPDOWN*>(lParam);
                            // Get screen coordinates of the button.
                            POINT               pt;
                            pt.x = pDropDown->rcButton.left;
                            pt.y = pDropDown->rcButton.bottom;
                            ClientToScreen(pDropDown->hdr.hwndFrom, &pt);
                            // Create a menu and add items.
                            HMENU hSplitMenu = CreatePopupMenu();
                            if (!hSplitMenu)
                                break;
                            OnOutOfScope(DestroyMenu(hSplitMenu));

                            // Enable dark mode for the menu
                            DarkModeHelper::EnableDarkModeForMenu(*this, m_isDarkMode);

                            if (pDropDown->hdr.hwndFrom == GetDlgItem(*this, IDOK))
                            {
                                auto buf    = GetDlgItemText(IDC_SEARCHPATH);
                                bool bIsDir = PathIsDirectory(buf.get());
                                if ((!bIsDir) && wcschr(buf.get(), L'|'))
                                    bIsDir = true; // assume directories in case of multiple paths
                                m_bUseRegex              = (IsDlgButtonChecked(*this, IDC_REGEXRADIO) == BST_CHECKED);

                                auto sInverseSearch      = TranslatedString(hResource, IDS_INVERSESEARCH);
                                auto sSearchInFoundFiles = TranslatedString(hResource, IDS_SEARCHINFOUNDFILES);
                                auto sCaptureSearch      = TranslatedString(hResource, IDS_CAPTURESEARCH);
                                AppendMenu(hSplitMenu, bIsDir ? MF_STRING : MF_STRING | MF_DISABLED, IDC_INVERSESEARCH, sInverseSearch.c_str());
                                AppendMenu(hSplitMenu, m_items.empty() ? MF_STRING | MF_DISABLED : MF_STRING, IDC_SEARCHINFOUNDFILES, sSearchInFoundFiles.c_str());
                                AppendMenu(hSplitMenu, m_bUseRegex && GetDlgItemTextLength(IDC_REPLACETEXT) ? MF_STRING : MF_STRING | MF_DISABLED, IDC_CAPTURESEARCH, sCaptureSearch.c_str());
                            }
                            else if (pDropDown->hdr.hwndFrom == GetDlgItem(*this, IDC_REPLACE))
                            {
                                auto sReplaceInFoundFiles = TranslatedString(hResource, IDS_REPLACEINFOUNDFILES);
                                AppendMenu(hSplitMenu, m_items.empty() ? MF_STRING | MF_DISABLED : MF_STRING, IDC_REPLACEINFOUNDFILES, sReplaceInFoundFiles.c_str());
                            }
                            // Display the menu.
                            TrackPopupMenu(hSplitMenu, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, *this, nullptr);

                            return TRUE;
                        }
                        default:
                            break;
                    }
                    break;
                case IDC_UPDATELINK:
                    switch (reinterpret_cast<LPNMHDR>(lParam)->code)
                    {
                        case NM_CLICK:
                        case NM_RETURN:
                        {
                            PNMLINK pNMLink = reinterpret_cast<PNMLINK>(lParam);
                            LITEM   item    = pNMLink->item;
                            if (item.iLink == 0)
                            {
                                ShellExecute(*this, L"open", item.szUrl, nullptr, nullptr, SW_SHOW);
                            }
                            break;
                        }
                        default:
                            break;
                    }
                    break;
                case IDC_ABOUTLINK:
                    switch (reinterpret_cast<LPNMHDR>(lParam)->code)
                    {
                        case NM_CLICK:
                        case NM_RETURN:
                        {
                            PNMLINK pNMLink = reinterpret_cast<PNMLINK>(lParam);
                            LITEM   item    = pNMLink->item;
                            if (item.iLink == 0)
                            {
                                CAboutDlg dlgAbout(*this);
                                dlgAbout.DoModal(hResource, IDD_ABOUT, *this);
                            }
                            break;
                        }
                        default:
                            break;
                    }
                    break;
            }
        }
        break;
        case WM_SIZE:
        {
            m_resizer.DoResize(LOWORD(lParam), HIWORD(lParam));
        }
        break;
        case WM_GETMINMAXINFO:
        {
            MINMAXINFO* mmi       = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = m_resizer.GetDlgRectScreen()->right;
            mmi->ptMinTrackSize.y = m_resizer.GetDlgRectScreen()->bottom;
            return 0;
        }
        case WM_DPICHANGED:
        {
            const RECT* rect = reinterpret_cast<RECT*>(lParam);
            SetWindowPos(*this, nullptr, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
            ::RedrawWindow(*this, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_ERASE | RDW_INTERNALPAINT | RDW_ALLCHILDREN | RDW_UPDATENOW);
        }
        break;
        case WM_SETCURSOR:
        {
            if (m_dwThreadRunning && LOWORD(lParam) == 1)
            {
                SetCursor(LoadCursor(nullptr, IDC_APPSTARTING));
                return TRUE;
            }
            return FALSE;
        }
        case SEARCH_START:
        {
            m_sortByLine    = false;
            m_totalItems    = 0;
            m_searchedItems = 0;
            m_totalMatches  = 0;
            m_selectedItems = 0;
            UpdateInfoLabel();
            // reset the sort indicator
            HDITEM hd         = {};
            hd.mask           = HDI_FORMAT;
            HWND hListControl = GetDlgItem(*this, IDC_RESULTLIST);
            HWND hHeader      = ListView_GetHeader(hListControl);
            int  iCount       = Header_GetItemCount(hHeader);
            for (int i = 0; i < iCount; ++i)
            {
                Header_GetItem(hHeader, i, &hd);
                hd.fmt &= ~(HDF_SORTDOWN | HDF_SORTUP);
                Header_SetItem(hHeader, i, &hd);
            }

            SetTimer(*this, LABELUPDATETIMER, 200, nullptr);
        }
        break;
        case SEARCH_FOUND:
        {
            auto searchInfo = reinterpret_cast<CSearchInfo*>(lParam);
            m_totalMatches += static_cast<int>(searchInfo->matchCount);
            if ((wParam != 0) || m_searchString.empty() || searchInfo->readError || !searchInfo->exception.empty() || m_bNotSearch)
            {
                AddFoundEntry(searchInfo);
            }
        }
        break;
        case SEARCH_PROGRESS:
        {
            if (wParam)
                m_searchedItems++;
            m_totalItems++;
        }
        break;
        case SEARCH_END:
        {
            AddFoundEntry(nullptr, true);
            doFilter();
            AutoSizeAllColumns();
            UpdateInfoLabel();
            ::SetDlgItemText(*this, IDOK, TranslatedString(hResource, IDS_SEARCH).c_str());
            AddToolTip(IDOK, TranslatedString(hResource, IDS_SHIFT_NOTSEARCH).c_str());
            DialogEnableWindow(IDC_RESULTFILES, true);
            DialogEnableWindow(IDC_RESULTCONTENT, true);
            ShowWindow(GetDlgItem(*this, IDC_FILTER), m_items.empty() ? SW_HIDE : SW_SHOW);
            ShowWindow(GetDlgItem(*this, IDC_PROGRESS), SW_HIDE);
            SendDlgItemMessage(*this, IDC_PROGRESS, PBM_SETMARQUEE, 0, 0);
            if (m_pTaskbarList)
                m_pTaskbarList->SetProgressState(*this, TBPF_NOPROGRESS);
            ShowWindow(GetDlgItem(*this, IDC_EXPORT), m_items.empty() ? SW_HIDE : SW_SHOW);
            KillTimer(*this, LABELUPDATETIMER);
        }
        break;
        case WM_TIMER:
        {
            if (wParam == LABELUPDATETIMER)
            {
                AddFoundEntry(nullptr, true);
                UpdateInfoLabel();
            }
            else if (wParam == FILTERTIMER)
            {
                KillTimer(*this, FILTERTIMER);
                doFilter();
            }
        }
        break;
        case WM_HELP:
        {
            if (m_rtfDialog == nullptr)
            {
                m_rtfDialog = std::make_unique<CInfoRtfDialog>();
            }
            m_rtfDialog->ShowModeless(g_hInst, *this, "grepWin help", IDR_INFODLG, L"RTF", IDI_GREPWIN, 400, 600);
            // ensure that the dialog is not too big and always visible on the screen
            RECT dlgRect{};
            GetWindowRect(*this, &dlgRect);
            WINDOWPLACEMENT placement{};
            placement.length           = sizeof(WINDOWPLACEMENT);
            placement.showCmd          = SW_SHOW;
            placement.rcNormalPosition = dlgRect;
            auto quarterWidth          = (dlgRect.right - dlgRect.left) / 4;
            placement.rcNormalPosition.left += quarterWidth;
            placement.rcNormalPosition.right -= quarterWidth;
            SetWindowPlacement(*m_rtfDialog, &placement);
        }
        break;
        case WM_SYSCOMMAND:
        {
            switch (wParam & 0xFFFF)
            {
                case ID_ABOUTBOX:
                {
                    CAboutDlg dlgAbout(*this);
                    dlgAbout.DoModal(hResource, IDD_ABOUT, *this);
                }
                break;
                case ID_CLONE:
                {
                    CloneWindow();
                }
                break;
                default:
                    break;
            }
        }
        break;
        case WM_SETTINGCHANGE:
        {
            // Detect system theme changes (Windows 10 1903+)
            if (lParam && lstrcmp(reinterpret_cast<LPCWSTR>(lParam), L"ImmersiveColorSet") == 0)
            {
                // System theme changed, update our dark mode state
                m_isDarkMode = CTheme::Instance().IsDarkTheme();
                DarkModeHelper::Instance().AllowDarkModeForApp(m_isDarkMode);
                CTheme::Instance().SetThemeForDialog(*this, m_isDarkMode);
                DarkModeHelper::Instance().RefreshTitleBarThemeColor(*this, m_isDarkMode);

                // Update size grip
                m_resizer.UseSizeGrip(!m_isDarkMode);

                // Reapply Mica backdrop
                DarkModeHelper::ApplyMicaBackdrop(*this);

                // Force redraw of all controls
                InvalidateRect(*this, nullptr, TRUE);
            }
        }
        break;
        case WM_COPYDATA:
        {
            if (lParam)
            {
                PCOPYDATASTRUCT pCopyData = reinterpret_cast<PCOPYDATASTRUCT>(lParam);
                std::wstring    newPath   = std::wstring(static_cast<LPCTSTR>(pCopyData->lpData), pCopyData->cbData / sizeof(wchar_t));
                if (!newPath.empty())
                {
                    auto buf     = GetDlgItemText(IDC_SEARCHPATH);
                    m_searchPath = buf.get();

                    if (wParam == 1 || m_searchPath.empty())
                        m_searchPath = newPath;
                    else
                    {
                        // Look for duplicates.
                        bool   exists      = false;
                        size_t substrBegin = 0;
                        for (;;)
                        {
                            size_t sepPos = m_searchPath.find(L'|', substrBegin);
                            exists        = m_searchPath.compare(substrBegin, sepPos - substrBegin, newPath) == 0;
                            if (exists || sepPos == std::wstring::npos)
                                break;
                            substrBegin = sepPos + 1;
                        }

                        if (!exists)
                        {
                            // Append to existent paths.
                            m_searchPath += L'|';
                            m_searchPath += newPath;
                        }
                    }
                    SetDlgItemText(hwndDlg, IDC_SEARCHPATH, m_searchPath.c_str());
                    g_startTime = GetTickCount64();
                }
            }
            return TRUE;
        }
        case WM_EDITDBLCLICK:
        {
            switch (wParam)
            {
                case IDC_PATTERN:
                {
                    m_autoCompleteFilePatterns.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST | ACO_NOPREFIXFILTERING);
                    ::SetFocus(GetDlgItem(*this, IDC_PATTERN));
                    SendDlgItemMessage(*this, IDC_PATTERN, WM_KEYDOWN, VK_DOWN, 0);
                }
                break;
                case IDC_EXCLUDEDIRSPATTERN:
                {
                    m_autoCompleteExcludeDirsPatterns.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST | ACO_NOPREFIXFILTERING);
                    ::SetFocus(GetDlgItem(*this, IDC_EXCLUDEDIRSPATTERN));
                    SendDlgItemMessage(*this, IDC_EXCLUDEDIRSPATTERN, WM_KEYDOWN, VK_DOWN, 0);
                }
                break;
                case IDC_SEARCHTEXT:
                {
                    m_autoCompleteSearchPatterns.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST | ACO_NOPREFIXFILTERING);
                    ::SetFocus(GetDlgItem(*this, IDC_SEARCHTEXT));
                    SendDlgItemMessage(*this, IDC_SEARCHTEXT, WM_KEYDOWN, VK_DOWN, 0);
                }
                break;
                case IDC_REPLACETEXT:
                {
                    m_autoCompleteReplacePatterns.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST | ACO_NOPREFIXFILTERING);
                    ::SetFocus(GetDlgItem(*this, IDC_REPLACETEXT));
                    SendDlgItemMessage(*this, IDC_REPLACETEXT, WM_KEYDOWN, VK_DOWN, 0);
                }
                break;
                case IDC_SEARCHPATH:
                {
                    m_autoCompleteSearchPaths.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST | ACO_NOPREFIXFILTERING);
                    ::SetFocus(GetDlgItem(*this, IDC_SEARCHPATH));
                    SendDlgItemMessage(*this, IDC_SEARCHPATH, WM_KEYDOWN, VK_DOWN, 0);
                }
                break;
                case IDC_FILTER:
                {
                    SetDlgItemText(*this, IDC_FILTER, L"");
                }
                break;
                default:
                    break;
            }
            return TRUE;
        }
        case WM_GREPWIN_THREADEND:
        {
            if (m_endDialog)
                EndDialog(m_hwnd, IDOK);
        }
        break;
        case WM_BOOKMARK:
        {
            if (m_bookmarksDlg)
            {
                m_searchString            = m_bookmarksDlg->GetSelectedSearchString();
                m_replaceString           = m_bookmarksDlg->GetSelectedReplaceString();
                m_bUseRegex               = m_bookmarksDlg->GetSelectedUseRegex();

                m_bCaseSensitive          = m_bookmarksDlg->GetSelectedSearchCase();
                m_bDotMatchesNewline      = m_bookmarksDlg->GetSelectedDotMatchNewline();
                m_bCreateBackup           = m_bookmarksDlg->GetSelectedBackup();
                m_bKeepFileDate           = m_bookmarksDlg->GetSelectedKeepFileDate();
                m_bWholeWords             = m_bookmarksDlg->GetSelectedWholeWords();
                m_bUTF8                   = m_bookmarksDlg->GetSelectedTreatAsUtf8();
                m_bForceBinary            = m_bookmarksDlg->GetSelectedTreatAsBinary();
                m_bIncludeSystem          = m_bookmarksDlg->GetSelectedIncludeSystem();
                m_bIncludeSubfolders      = m_bookmarksDlg->GetSelectedIncludeFolder();
                m_bIncludeSymLinks        = m_bookmarksDlg->GetSelectedIncludeSymLinks();
                m_bIncludeHidden          = m_bookmarksDlg->GetSelectedIncludeHidden();
                m_bIncludeBinary          = m_bookmarksDlg->GetSelectedIncludeBinary();
                m_excludeDirsPatternRegex = m_bookmarksDlg->GetSelectedExcludeDirs();
                m_patternRegex            = m_bookmarksDlg->GetSelectedFileMatch();
                m_bUseRegexForPaths       = m_bookmarksDlg->GetSelectedFileMatchRegex();
                if (!m_bookmarksDlg->GetPath().empty())
                {
                    m_searchPath = m_bookmarksDlg->GetPath();
                    SetDlgItemText(*this, IDC_SEARCHPATH, m_searchPath.c_str());
                }

                SetDlgItemText(*this, IDC_SEARCHTEXT, m_searchString.c_str());
                SetDlgItemText(*this, IDC_REPLACETEXT, m_replaceString.c_str());
                CheckRadioButton(*this, IDC_REGEXRADIO, IDC_TEXTRADIO, m_bUseRegex ? IDC_REGEXRADIO : IDC_TEXTRADIO);
                bool isTextMode = IsDlgButtonChecked(*this, IDC_TEXTRADIO);
                SetSearchModeUI(isTextMode);

                SendDlgItemMessage(*this, IDC_INCLUDESUBFOLDERS, BM_SETCHECK, m_bIncludeSubfolders ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_INCLUDESYMLINK, BM_SETCHECK, m_bIncludeSymLinks ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_CREATEBACKUP, BM_SETCHECK, m_bCreateBackup ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_KEEPFILEDATECHECK, BM_SETCHECK, m_bKeepFileDate ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_UTF8, BM_SETCHECK, m_bUTF8 ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_BINARY, BM_SETCHECK, m_bForceBinary ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_INCLUDESYSTEM, BM_SETCHECK, m_bIncludeSystem ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_INCLUDEHIDDEN, BM_SETCHECK, m_bIncludeHidden ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_INCLUDEBINARY, BM_SETCHECK, m_bIncludeBinary ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_CASE_SENSITIVE, BM_SETCHECK, m_bCaseSensitive ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_DOTMATCHNEWLINE, BM_SETCHECK, m_bDotMatchesNewline ? BST_CHECKED : BST_UNCHECKED, 0);
                SendDlgItemMessage(*this, IDC_WHOLEWORDS, BM_SETCHECK, m_bWholeWords ? BST_CHECKED : BST_UNCHECKED, 0);

                CheckRadioButton(*this, IDC_FILEPATTERNREGEX, IDC_FILEPATTERNTEXT, m_bUseRegexForPaths ? IDC_FILEPATTERNREGEX : IDC_FILEPATTERNTEXT);
                SetDlgItemText(*this, IDC_EXCLUDEDIRSPATTERN, m_excludeDirsPatternRegex.c_str());
                SetDlgItemText(*this, IDC_PATTERN, m_patternRegex.c_str());
            }
        }
        break;
        default:
            return FALSE;
    }
    return FALSE;
}

LRESULT CSearchDlg::DoCommand(int id, int msg)
{
    switch (id)
    {
        case IDC_REPLACE:
        case IDOK:
        case IDC_INVERSESEARCH:
        case IDC_SEARCHINFOUNDFILES:
        case IDC_CAPTURESEARCH:
        case IDC_REPLACEINFOUNDFILES:
        {
            if (m_dwThreadRunning)
            {
                m_cancelled = true;
            }
            else
            {
                ::SetFocus(GetDlgItem(*this, IDOK));
                if (!SaveSettings())
                    break;

                CStringUtils::rtrim(m_searchPath, L"\\/");
                SearchReplace(m_searchPath, L"/", L"\\");
                SearchReplace(m_searchPath, L"\\|", L"|");

                if (PathIsRelative(m_searchPath.c_str()))
                {
                    ShowEditBalloon(IDC_SEARCHPATH, TranslatedString(hResource, IDS_ERR_INVALID_PATH).c_str(), TranslatedString(hResource, IDS_ERR_RELATIVEPATH).c_str());
                    break;
                }
                std::vector<std::wstring> searchPaths;
                stringtok(searchPaths, m_searchPath, true);
                for (const auto& sp : searchPaths)
                {
                    if (!PathFileExists(sp.c_str()))
                    {
                        auto sErr = TranslatedString(hResource, IDS_ERR_PATHNOTEXIST);
                        sErr      = CStringUtils::Format(sErr.c_str(), sp.c_str());
                        ShowEditBalloon(IDC_SEARCHPATH, TranslatedString(hResource, IDS_ERR_INVALID_PATH).c_str(), sErr.c_str());
                        break;
                    }
                }

                if ((id == IDC_SEARCHINFOUNDFILES || id == IDC_REPLACEINFOUNDFILES) && (!m_items.empty()))
                {
                    m_searchPath.clear();
                    for (const auto& item : m_items)
                    {
                        if (!m_searchPath.empty())
                            m_searchPath += L"|";
                        m_searchPath += item->filePath;
                    }
                }
                if (!m_bUseRegex && m_bWholeWords)
                {
                    // check if the search string contains only word characters, otherwise whole word search is not possible
                    bool hasOnlyWordChars = true;
                    for (wchar_t ch : m_searchString)
                    {
                        if (!iswalnum(ch) && ch != L'_')
                        {
                            hasOnlyWordChars = false;
                            break;
                        }
                    }
                    if (!hasOnlyWordChars)
                    {
                        ShowEditBalloon(IDC_SEARCHTEXT, TranslatedString(hResource, IDS_ERR_INVALID_TEXT).c_str(), TranslatedString(hResource, IDS_ERR_WHOLEWORDNOTPOSSIBLE).c_str());
                        break;
                    }
                }
                m_searchedItems = 0;
                m_totalItems    = 0;

                ShowWindow(GetDlgItem(*this, IDC_EXPORT), SW_HIDE);
                m_origItems.clear();
                m_items.clear();
                m_listItems.clear();
                m_backupAndTempFiles.clear();
                SetDlgItemText(*this, IDC_FILTER, L"");

                HWND hListControl = GetDlgItem(*this, IDC_RESULTLIST);
                ListView_SetItemCount(hListControl, 0);
                DialogEnableWindow(IDC_RESULTFILES, false);
                DialogEnableWindow(IDC_RESULTCONTENT, false);

                m_autoCompleteFilePatterns.AddEntry(m_patternRegex.c_str());
                m_autoCompleteExcludeDirsPatterns.AddEntry(m_excludeDirsPatternRegex.c_str());
                m_autoCompleteSearchPatterns.AddEntry(m_searchString.c_str());
                m_autoCompleteReplacePatterns.AddEntry(m_replaceString.c_str());
                m_autoCompleteSearchPaths.AddEntry(m_searchPath.c_str());

                if (!m_bNoSaveSettings)
                {
                    m_autoCompleteFilePatterns.Save();
                    m_autoCompleteExcludeDirsPatterns.Save();
                    m_autoCompleteSearchPatterns.Save();
                    m_autoCompleteReplacePatterns.Save();
                    m_autoCompleteSearchPaths.Save();
                }

                m_bReplace = (id == IDC_REPLACE || id == IDC_REPLACEINFOUNDFILES);

                if (m_bReplace && !m_bCreateBackup && (m_bConfirmationOnReplace || m_replaceString.empty()))
                {
                    auto noWarnIfNoBackup = bPortable ? !!_wtoi(g_iniFile.GetValue(L"settings", L"nowarnifnobackup", L"0")) : static_cast<DWORD>(CRegStdDWORD(L"Software\\grepWin\\nowarnifnobackup", FALSE));
                    if (!noWarnIfNoBackup)
                    {
                        // compact the search and replace strings for the message box
                        auto compactStrings = [](const std::wstring& str, size_t n) {
                            if (str.length() > n)
                            {
                                size_t half = n / 2;
                                return str.substr(0, half - 3) + L"  ...  " + str.substr(str.length() - half + 3);
                            }
                            return str;
                        };

                        auto compactSearchString  = compactStrings(m_searchString, 60);
                        auto compactReplaceString = compactStrings(m_replaceString, 60);
                        auto msgText              = CStringUtils::Format(static_cast<LPCWSTR>(TranslatedString(hResource, IDS_REPLACECONFIRM).c_str()),
                                                                         compactSearchString.c_str(),
                                                                         compactReplaceString.empty() ? static_cast<LPCWSTR>(TranslatedString(hResource, IDS_ANEMPTYSTRING).c_str()) : compactReplaceString.c_str());
                        if (::MessageBox(*this, msgText.c_str(), L"grepWin", MB_ICONQUESTION | MB_YESNO) != IDYES)
                        {
                            break;
                        }
                    }
                }
                if (m_bReplace && m_bUTF8)
                {
                    if (g_utf8ReplaceWarningShownForSearchPath != m_searchPath)
                    {
                        g_utf8ReplaceWarningShownForSearchPath = m_searchPath;
                        auto utf8OptionText                    = GetDlgItemText(IDC_UTF8);
                        auto msgText                           = CStringUtils::Format(TranslatedString(hResource, IDS_REPLACEUTF8).c_str(),
                                                                                      utf8OptionText.get());
                        if (::MessageBox(*this, msgText.c_str(), L"grepWin", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
                        {
                            break;
                        }
                    }
                }
                else
                    g_utf8ReplaceWarningShownForSearchPath.clear();
                m_bConfirmationOnReplace = true;
                m_bNotSearch             = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (id == IDC_INVERSESEARCH)
                    m_bNotSearch = true;
                m_bCaptureSearch = false;
                if (id == IDC_CAPTURESEARCH)
                {
                    m_bCaptureSearch = true;
                    m_bNotSearch     = false;
                    m_bReplace       = false;
                }
                if (m_bReplace)
                {
                    m_replaceString = ExpandString(m_replaceString);
                    m_bNotSearch    = false;
                }

                if (m_searchString.empty() || m_bNotSearch)
                {
                    // switch to file view
                    CheckRadioButton(*this, IDC_RESULTFILES, IDC_RESULTCONTENT, IDC_RESULTFILES);
                    m_showContent = false;
                    InitResultList();
                }
                else if (!m_replaceString.empty() && id == IDC_CAPTURESEARCH)
                {
                    // switch to content view
                    CheckRadioButton(*this, IDC_RESULTFILES, IDC_RESULTCONTENT, IDC_RESULTCONTENT);
                    m_showContent = true;
                    InitResultList();
                }

                m_dwThreadRunning = true;
                m_cancelled       = false;
                SetDlgItemText(*this, IDOK, TranslatedString(hResource, IDS_STOP).c_str());
                AddToolTip(IDOK, L"");
                ShowWindow(GetDlgItem(*this, IDC_FILTER), SW_HIDE);
                ShowWindow(GetDlgItem(*this, IDC_PROGRESS), SW_SHOW);
                SendDlgItemMessage(*this, IDC_PROGRESS, PBM_SETMARQUEE, 1, 0);
                if (m_pTaskbarList)
                    m_pTaskbarList->SetProgressState(*this, TBPF_INDETERMINATE);
                // now start the thread which does the searching
                DWORD  dwThreadId = 0;
                HANDLE hThread    = CreateThread(nullptr, // no security attribute
                                                 0,       // default stack size
                                                 SearchThreadEntry,
                                                 static_cast<LPVOID>(this), // thread parameter
                                                 0,                         // not suspended
                                                 &dwThreadId);              // returns thread ID
                if (hThread != nullptr)
                {
                    // Closing the handle of a running thread just decreases
                    // the ref count for the thread object.
                    CloseHandle(hThread);
                }
                else
                {
                    SendMessage(*this, SEARCH_END, 0, 0);
                }
            }
        }
        break;
        case IDCANCEL:
        {
            if (m_updateCheckThread.joinable())
                m_updateCheckThread.join();
            bool escClose = !!static_cast<DWORD>(CRegStdDWORD(L"Software\\grepWin\\escclose", FALSE));
            if (bPortable)
                escClose = !!_wtoi(g_iniFile.GetValue(L"settings", L"escclose", L"0"));
            if (escClose)
            {
                if (m_dwThreadRunning)
                    m_cancelled = true;
                else
                {
                    SaveSettings();
                    if (!m_bNoSaveSettings)
                    {
                        m_autoCompleteFilePatterns.Save();
                        m_autoCompleteExcludeDirsPatterns.Save();
                        m_autoCompleteSearchPatterns.Save();
                        m_autoCompleteReplacePatterns.Save();
                        m_autoCompleteSearchPaths.Save();
                    }
                    EndDialog(*this, IDCANCEL);
                }
            }
        }
        break;
        case IDC_RADIO_DATE_ALL:
        case IDC_RADIO_DATE_NEWER:
        case IDC_RADIO_DATE_OLDER:
        case IDC_RADIO_DATE_BETWEEN:
        {
            auto isBetween = IsDlgButtonChecked(*this, IDC_RADIO_DATE_BETWEEN) == BST_CHECKED;
            ShowWindow(GetDlgItem(*this, IDC_DATEPICK2), isBetween ? SW_SHOW : SW_HIDE);
            ShowWindow(GetDlgItem(*this, IDC_DATEPICK1), IsDlgButtonChecked(*this, IDC_RADIO_DATE_ALL) ? SW_HIDE : SW_SHOW);
        }
        break;
        case IDC_TESTREGEX:
        {
            // get all the information we need from the dialog
            auto buf        = GetDlgItemText(IDC_SEARCHTEXT);
            m_searchString  = buf.get();
            buf             = GetDlgItemText(IDC_REPLACETEXT);
            m_replaceString = buf.get();

            SaveSettings();
            CRegexTestDlg dlg(*this);
            dlg.bCaseSensitive     = m_bCaseSensitive;
            dlg.bDotMatchesNewline = m_bDotMatchesNewline;
            dlg.SetStrings(m_searchString, m_replaceString);
            if (dlg.DoModal(hResource, IDD_REGEXTEST, *this) == IDOK)
            {
                m_searchString  = dlg.GetSearchString();
                m_replaceString = dlg.GetReplaceString();
                SetDlgItemText(*this, IDC_SEARCHTEXT, m_searchString.c_str());
                SetDlgItemText(*this, IDC_REPLACETEXT, m_replaceString.c_str());
            }
        }
        break;
        case IDC_NEWINSTANCE:
            CloneWindow();
            break;
        case IDC_SEARCHPATHMULTILINEEDIT:
        {
            auto paths = std::wstring(GetDlgItemText(IDC_SEARCHPATH).get());

            SearchReplace(paths, L"|", L"\r\n");
            CMultiLineEditDlg editDlg(*this);
            editDlg.SetString(paths);

            if (editDlg.DoModal(hResource, IDD_MULTILINEEDIT, *this) == IDOK)
            {
                std::wstring text = editDlg.GetSearchString();
                SearchReplace(text, L"\r\n", L"|");
                SetDlgItemText(*this, IDC_SEARCHPATH, text.c_str());
            }
            ::SetFocus(GetDlgItem(*this, IDC_SEARCHPATH));
        }
        break;
        case IDC_SEARCHPATHBROWSE:
        {
            CBrowseFolder browse;

            auto          path = GetDlgItemText(IDC_SEARCHPATH);
            if (!PathFileExists(path.get()))
            {
                auto ptr = wcsstr(path.get(), L"|");
                if (ptr)
                    *ptr = 0;
                else
                    path.get()[0] = 0;
            }
            if (wcsstr(path.get(), L"..") != nullptr)
            {
                ShowEditBalloon(IDC_SEARCHPATH, TranslatedString(hResource, IDS_ERR_INVALID_PATH).c_str(), TranslatedString(hResource, IDS_ERR_RELATIVEPATH).c_str());
                break;
            }

            std::vector<std::wstring> paths;
            browse.SetInfo(TranslatedString(hResource, IDS_SELECTPATHTOSEARCH).c_str());
            if (browse.Show(*this, paths, m_searchPath) == CBrowseFolder::RetVal::Ok)
            {
                std::wstring pathString;
                for (const auto& selPath : paths)
                {
                    if (pathString.empty())
                        pathString = selPath;
                    else
                    {
                        pathString += L"|";
                        pathString += selPath;
                    }
                }
                SetDlgItemText(*this, IDC_SEARCHPATH, pathString.c_str());
                m_searchPath = pathString;
            }
        }
        break;
        // validation_group { // initialize them in bottom up order for this control
        case IDC_SEARCHPATH:
        {
            if (msg == EN_CHANGE)
            {
                if (m_autoCompleteSearchPaths.GetOptions() & ACO_NOPREFIXFILTERING)
                    m_autoCompleteSearchPaths.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST);
                auto     buf  = GetDlgItemText(IDC_SEARCHPATH);
                wchar_t* path = buf.get();
                wchar_t* p    = wcschr(path, L'|');
                if (p != nullptr)
                {
                    *p = L'\x00';
                }
                // dir
                bool bValid    = PathIsDirectory(path);
                m_hasSearchDir = bValid; // only the 1st of multiple
                DialogEnableWindow(IDC_ALLSIZERADIO, bValid);
                DialogEnableWindow(IDC_SIZERADIO, bValid);
                DialogEnableWindow(IDC_SIZECOMBO, bValid);
                DialogEnableWindow(IDC_SIZEEDIT, bValid);
                //
                DialogEnableWindow(IDC_INCLUDESYSTEM, bValid);
                DialogEnableWindow(IDC_INCLUDEHIDDEN, bValid);
                DialogEnableWindow(IDC_INCLUDESUBFOLDERS, bValid);
                DialogEnableWindow(IDC_INCLUDEBINARY, bValid);
                DialogEnableWindow(IDC_INCLUDESYMLINK, bValid);
                //
                DialogEnableWindow(IDC_RADIO_DATE_ALL, bValid);
                DialogEnableWindow(IDC_RADIO_DATE_NEWER, bValid);
                DialogEnableWindow(IDC_RADIO_DATE_OLDER, bValid);
                DialogEnableWindow(IDC_RADIO_DATE_BETWEEN, bValid);
                //
                bool bIncludeSubfolders = bValid && (IsDlgButtonChecked(*this, IDC_INCLUDESUBFOLDERS) == BST_CHECKED);
                DialogEnableWindow(IDC_EXCLUDEDIRSPATTERN, bIncludeSubfolders);
                DialogEnableWindow(IDC_EXCLUDEDIRMRU, bIncludeSubfolders);
                DialogEnableWindow(IDC_PATTERN, bValid);
                DialogEnableWindow(IDC_PATTERNMRU, bValid);
                //
                DialogEnableWindow(IDC_FILEPATTERNREGEX, bValid);
                DialogEnableWindow(IDC_FILEPATTERNTEXT, bValid);
                if (!bValid)
                {
                    // or file
                    bValid = PathFileExists(path);
                }
                m_bSearchPathValid = bValid;
                RedrawWindow(GetDlgItem(*this, IDC_SEARCHPATH), nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);

                // change the dialog title to "grepWin : search/path"
                wchar_t compactPath[100] = {};
                PathCompactPathEx(compactPath, path, 40, 0);
                wchar_t titleBuf[MAX_PATH] = {};
                swprintf_s(titleBuf, _countof(titleBuf), L"grepWin : %s", compactPath);
                SetWindowText(*this, titleBuf);
            }
        }
        case IDC_REGEXRADIO:
        case IDC_TEXTRADIO:
        {
            if (id != IDC_SEARCHPATH)
            {
                bool isTextMode = IsDlgButtonChecked(*this, IDC_TEXTRADIO);
                SetSearchModeUI(isTextMode);
            }
        }
        case IDC_SEARCHTEXT:
        {
            if (id == IDC_REGEXRADIO || id == IDC_TEXTRADIO || (msg == EN_CHANGE && id == IDC_SEARCHTEXT))
            {
                if (m_autoCompleteSearchPatterns.GetOptions() & ACO_NOPREFIXFILTERING)
                    m_autoCompleteSearchPatterns.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST);
                std::wstring search = GetDlgItemText(IDC_SEARCHTEXT).get();
                m_searchValidLength = static_cast<int>(search.length());
                if (IsDlgButtonChecked(*this, IDC_REGEXRADIO) == BST_CHECKED)
                {
                    removeGrepWinExtVariables(search);
                    if (m_searchValidLength > 0 && !isRegexValid(search))
                    {
                        m_searchValidLength = -1;
                    }
                }
                DialogEnableWindow(IDC_ADDTOBOOKMARKS, m_searchValidLength > 0);
                RedrawWindow(GetDlgItem(*this, IDC_SEARCHTEXT), nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
            }
        }
        case IDC_REPLACETEXT:
        {
            if (id == IDC_REGEXRADIO || id == IDC_TEXTRADIO || (msg == EN_CHANGE && id == IDC_REPLACETEXT))
            {
                if (m_autoCompleteReplacePatterns.GetOptions() & ACO_NOPREFIXFILTERING)
                    m_autoCompleteReplacePatterns.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST);
                std::wstring replace = GetDlgItemText(IDC_REPLACETEXT).get();
                m_replaceValidLength = static_cast<int>(replace.length());
            }
        }
        case IDC_FILEPATTERNREGEX:
        case IDC_FILEPATTERNTEXT:
        case IDC_PATTERN:
        {
            if (id == IDC_FILEPATTERNREGEX || id == IDC_FILEPATTERNTEXT || (msg == EN_CHANGE && id == IDC_PATTERN))
            {
                if (m_autoCompleteFilePatterns.GetOptions() & ACO_NOPREFIXFILTERING)
                    m_autoCompleteFilePatterns.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST);
                if (IsDlgButtonChecked(*this, IDC_FILEPATTERNREGEX) == BST_CHECKED)
                {
                    auto     buf                  = GetDlgItemText(IDC_PATTERN);
                    wchar_t* str                  = buf.get();
                    m_bFileNameMatchingRegexValid = (wcslen(str) == 0 || isRegexValid(str));
                }
                else
                {
                    m_bFileNameMatchingRegexValid = TRUE;
                }
                RedrawWindow(GetDlgItem(*this, IDC_PATTERN), nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
            }

            // all grouped conditions
            bool bValid = m_bSearchPathValid;
            if (bValid && m_hasSearchDir)
            {
                bValid = m_bExcludeDirsRegexValid && m_bFileNameMatchingRegexValid;
            }
            DialogEnableWindow(IDOK, bValid && (m_searchValidLength >= 0));
            DialogEnableWindow(IDC_REPLACE, bValid && (m_searchValidLength > 0));
        }
        break;
        // } validation_group
        case IDC_INCLUDESUBFOLDERS:
        {
            if (msg == BN_CLICKED)
            {
                bool bIncludeSubfolders = (IsDlgButtonChecked(*this, IDC_INCLUDESUBFOLDERS) == BST_CHECKED);
                DialogEnableWindow(IDC_EXCLUDEDIRSPATTERN, bIncludeSubfolders);
                DialogEnableWindow(IDC_EXCLUDEDIRMRU, bIncludeSubfolders);
            }
        }
        break;
        case IDC_EXCLUDEDIRSPATTERN:
        {
            if (msg == EN_CHANGE)
            {
                if (m_autoCompleteExcludeDirsPatterns.GetOptions() & ACO_NOPREFIXFILTERING)
                    m_autoCompleteExcludeDirsPatterns.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST);
                auto     buf             = GetDlgItemText(IDC_EXCLUDEDIRSPATTERN);
                wchar_t* str             = buf.get();
                m_bExcludeDirsRegexValid = (wcslen(str) == 0 || isRegexValid(str));
                RedrawWindow(GetDlgItem(*this, IDC_EXCLUDEDIRSPATTERN), nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
            }
        }
        break;
        case IDC_SIZEEDIT:
        {
            if (msg == EN_CHANGE)
            {
                wchar_t buf[20] = {};
                ::GetDlgItemText(*this, IDC_SIZEEDIT, buf, _countof(buf));
                if (wcslen(buf))
                {
                    if (IsDlgButtonChecked(*this, IDC_ALLSIZERADIO) == BST_CHECKED)
                    {
                        CheckRadioButton(*this, IDC_ALLSIZERADIO, IDC_SIZERADIO, IDC_SIZERADIO);
                    }
                }
                else
                {
                    if (IsDlgButtonChecked(*this, IDC_SIZERADIO) == BST_CHECKED)
                    {
                        CheckRadioButton(*this, IDC_ALLSIZERADIO, IDC_SIZERADIO, IDC_ALLSIZERADIO);
                    }
                }
            }
        }
        break;
        case IDC_ADDTOBOOKMARKS:
        {
            auto buf                  = GetDlgItemText(IDC_SEARCHTEXT);
            m_searchString            = buf.get();
            buf                       = GetDlgItemText(IDC_REPLACETEXT);
            m_replaceString           = buf.get();
            buf                       = GetDlgItemText(IDC_EXCLUDEDIRSPATTERN);
            m_excludeDirsPatternRegex = buf.get();
            buf                       = GetDlgItemText(IDC_PATTERN);
            m_patternRegex            = buf.get();
            bool     bUseRegex        = (IsDlgButtonChecked(*this, IDC_REGEXRADIO) == BST_CHECKED);

            CNameDlg nameDlg(*this);
            if (nameDlg.DoModal(hResource, IDD_NAME, *this) == IDOK)
            {
                // add the bookmark
                CBookmarks bks;
                Bookmark   bk;
                bk.Name              = nameDlg.GetName();
                bk.Path              = nameDlg.IncludePath() ? m_searchPath : L"";
                bk.Search            = m_searchString;
                bk.Replace           = m_replaceString;
                bk.UseRegex          = bUseRegex;
                bk.CaseSensitive     = (IsDlgButtonChecked(*this, IDC_CASE_SENSITIVE) == BST_CHECKED);
                bk.DotMatchesNewline = (IsDlgButtonChecked(*this, IDC_DOTMATCHNEWLINE) == BST_CHECKED);
                bk.Backup            = (IsDlgButtonChecked(*this, IDC_CREATEBACKUP) == BST_CHECKED);
                bk.KeepFileDate      = (IsDlgButtonChecked(*this, IDC_KEEPFILEDATECHECK) == BST_CHECKED);
                bk.Utf8              = (IsDlgButtonChecked(*this, IDC_UTF8) == BST_CHECKED);
                bk.IncludeSystem     = (IsDlgButtonChecked(*this, IDC_INCLUDESYSTEM) == BST_CHECKED);
                bk.IncludeFolder     = (IsDlgButtonChecked(*this, IDC_INCLUDESUBFOLDERS) == BST_CHECKED);
                bk.IncludeSymLinks   = (IsDlgButtonChecked(*this, IDC_INCLUDESYMLINK) == BST_CHECKED);
                bk.IncludeHidden     = (IsDlgButtonChecked(*this, IDC_INCLUDEHIDDEN) == BST_CHECKED);
                bk.IncludeBinary     = (IsDlgButtonChecked(*this, IDC_INCLUDEBINARY) == BST_CHECKED);
                bk.ExcludeDirs       = m_excludeDirsPatternRegex;
                bk.FileMatch         = m_patternRegex;
                bk.FileMatchRegex    = (IsDlgButtonChecked(*this, IDC_FILEPATTERNREGEX) == BST_CHECKED);
                bks.Load();
                bks.AddBookmark(bk);
                bks.Save();
            }
        }
        break;
        case IDC_BOOKMARKS:
        {
            if (!m_bookmarksDlg)
                m_bookmarksDlg = std::make_unique<CBookmarksDlg>(*this);
            else
                m_bookmarksDlg->InitBookmarks();
            m_bookmarksDlg->ShowModeless(hResource, IDD_BOOKMARKS, *this);
        }
        break;
        case IDC_RESULTFILES:
        case IDC_RESULTCONTENT:
        {
            m_sortByLine = false;
            doFilter();
            InitResultList();
            FillResultList();
        }
        break;
        case IDC_SETTINGSBUTTON:
        {
            CSettingsDlg dlgSettings(*this);
            dlgSettings.DoModal(hResource, IDD_SETTINGS, *this);
            m_regBackupInFolder.read();
        }
        break;
        case IDC_EDITMULTILINE1:
        case IDC_EDITMULTILINE2:
        {
            int               uID      = (id == IDC_EDITMULTILINE1 ? IDC_SEARCHTEXT : IDC_REPLACETEXT);
            auto              buf      = GetDlgItemText(uID);
            std::wstring      ctrlText = buf.get();
            CMultiLineEditDlg editDlg(*this);
            editDlg.SetString(ctrlText);
            if (uID == IDC_REPLACETEXT)
                editDlg.setForReplace();
            if (IsDlgButtonChecked(*this, IDC_REGEXRADIO) == BST_CHECKED)
                editDlg.setForRegex();

            if (editDlg.DoModal(hResource, IDD_MULTILINEEDIT, *this) == IDOK)
            {
                std::wstring text = editDlg.GetSearchString();
                SetDlgItemText(*this, uID, text.c_str());
            }
            ::SetFocus(GetDlgItem(*this, uID));
        }
        break;
        case IDC_PATHMRU:
        {
            m_autoCompleteSearchPaths.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST | ACO_NOPREFIXFILTERING);
            ::SetFocus(GetDlgItem(*this, IDC_SEARCHPATH));
            SendDlgItemMessage(*this, IDC_SEARCHPATH, WM_KEYDOWN, VK_DOWN, 0);
        }
        break;
        case IDC_EXCLUDEDIRMRU:
        {
            m_autoCompleteExcludeDirsPatterns.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST | ACO_NOPREFIXFILTERING);
            ::SetFocus(GetDlgItem(*this, IDC_EXCLUDEDIRSPATTERN));
            SendDlgItemMessage(*this, IDC_EXCLUDEDIRSPATTERN, WM_KEYDOWN, VK_DOWN, 0);
        }
        break;
        case IDC_PATTERNMRU:
        {
            m_autoCompleteFilePatterns.SetOptions(ACO_UPDOWNKEYDROPSLIST | ACO_AUTOSUGGEST | ACO_NOPREFIXFILTERING);
            ::SetFocus(GetDlgItem(*this, IDC_PATTERN));
            SendDlgItemMessage(*this, IDC_PATTERN, WM_KEYDOWN, VK_DOWN, 0);
        }
        break;
        case IDC_EXPORT:
        {
            PreserveChdir      keepCwd;
            IFileSaveDialogPtr pfd;

            HRESULT            hr = pfd.CreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER);
            if (FailedShowMessage(hr))
                break;

            // Set the dialog options
            DWORD dwOptions;
            hr = pfd->GetOptions(&dwOptions);
            if (FailedShowMessage(hr))
                break;
            hr = pfd->SetOptions(dwOptions | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
            if (FailedShowMessage(hr))
                break;

            hr = pfd->SetTitle(TranslatedString(hResource, IDS_EXPORTTITLE).c_str());
            if (FailedShowMessage(hr))
                break;

            IFileDialogCustomizePtr pfdCustomize;
            hr = pfd.QueryInterface(IID_PPV_ARGS(&pfdCustomize));
            if (SUCCEEDED(hr))
            {
                auto exportpaths       = static_cast<DWORD>(CRegStdDWORD(L"Software\\grepWin\\export_paths")) != 0;
                auto exportlinenumbers = static_cast<DWORD>(CRegStdDWORD(L"Software\\grepWin\\export_linenumbers")) != 0;
                auto exportlinecontent = static_cast<DWORD>(CRegStdDWORD(L"Software\\grepWin\\export_linecontent")) != 0;
                if (bPortable)
                {
                    exportpaths       = _wtoi(g_iniFile.GetValue(L"export", L"paths", L"")) != 0;
                    exportlinenumbers = _wtoi(g_iniFile.GetValue(L"export", L"linenumbers", L"")) != 0;
                    exportlinecontent = _wtoi(g_iniFile.GetValue(L"export", L"linecontent", L"")) != 0;
                }

                if (!exportpaths && !exportlinenumbers && !exportlinecontent)
                    exportpaths = true;

                pfdCustomize->AddCheckButton(101, TranslatedString(hResource, IDS_EXPORTPATHS).c_str(), exportpaths);
                pfdCustomize->AddCheckButton(102, TranslatedString(hResource, IDS_EXPORTMATCHLINENUMBER).c_str(), exportlinenumbers);
                pfdCustomize->AddCheckButton(103, TranslatedString(hResource, IDS_EXPORTMATCHLINECONTENT).c_str(), exportlinecontent);
            }

            // Show the save file dialog
            hr = pfd->Show(*this);
            if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
                break;
            if (FailedShowMessage(hr))
                break;
            IShellItemPtr psiResult = nullptr;
            hr                      = pfd->GetResult(&psiResult);
            if (FailedShowMessage(hr))
                break;
            PWSTR pszPath = nullptr;
            hr            = psiResult->GetDisplayName(SIGDN_FILESYSPATH, &pszPath);
            if (FailedShowMessage(hr))
                break;
            std::wstring path = pszPath;
            CoTaskMemFree(pszPath);

            bool                    includePaths            = true;
            bool                    includeMatchLineNumbers = false;
            bool                    includeMatchLineTexts   = false;
            IFileDialogCustomizePtr pfdCustomizeRet;
            hr = pfd.QueryInterface(IID_PPV_ARGS(&pfdCustomizeRet));
            if (SUCCEEDED(hr))
            {
                BOOL bChecked = FALSE;
                pfdCustomizeRet->GetCheckButtonState(101, &bChecked);
                includePaths = (bChecked != 0);
                pfdCustomizeRet->GetCheckButtonState(102, &bChecked);
                includeMatchLineNumbers = (bChecked != 0);
                pfdCustomizeRet->GetCheckButtonState(103, &bChecked);
                includeMatchLineTexts = (bChecked != 0);
            }
            if (!includePaths && !includeMatchLineNumbers && !includeMatchLineTexts)
                includePaths = true;

            bool onlyPaths = !includeMatchLineNumbers && !includeMatchLineTexts;
            if (!path.empty())
            {
                std::ofstream file;
                file.open(path);

                if (file.is_open())
                {
                    if (onlyPaths)
                    {
                        for (const auto& item : m_items)
                        {
                            file << CUnicodeUtils::StdGetUTF8(item->filePath) << std::endl;
                        }
                    }
                    else
                    {
                        constexpr char separator = '*';
                        for (const auto& item : m_items)
                        {
                            for (size_t i = 0; i < item->matchLinesNumbers.size(); ++i)
                            {
                                bool needSeparator = false;
                                if (includePaths)
                                {
                                    file << CUnicodeUtils::StdGetUTF8(item->filePath);
                                    needSeparator = true;
                                }
                                if (includeMatchLineNumbers)
                                {
                                    if (needSeparator)
                                        file << separator;
                                    file << CStringUtils::Format("%lu", item->matchLinesNumbers[i]);
                                    needSeparator = true;
                                }
                                if (includeMatchLineTexts)
                                {
                                    if (needSeparator)
                                        file << separator;
                                    auto line = item->matchLinesMap.at(item->matchLinesNumbers[i]);
                                    CStringUtils::rtrim(line, L"\r\n");
                                    file << CUnicodeUtils::StdGetUTF8(line);
                                }
                                file << std::endl;
                            }
                        }
                    }

                    file.close();

                    if (bPortable)
                    {
                        g_iniFile.SetValue(L"export", L"paths", includePaths ? L"1" : L"0");
                        g_iniFile.SetValue(L"export", L"linenumbers", includeMatchLineNumbers ? L"1" : L"0");
                        g_iniFile.SetValue(L"export", L"linecontent", includeMatchLineTexts ? L"1" : L"0");
                    }
                    else
                    {
                        // ReSharper disable CppEntityAssignedButNoRead
                        auto exportPaths       = CRegStdDWORD(L"Software\\grepWin\\export_paths");
                        auto exportLineNumbers = CRegStdDWORD(L"Software\\grepWin\\export_linenumbers");
                        auto exportLineContent = CRegStdDWORD(L"Software\\grepWin\\export_linecontent");
                        // ReSharper restore CppEntityAssignedButNoRead

                        exportPaths            = includePaths ? 1 : 0;
                        exportLineNumbers      = includeMatchLineNumbers ? 1 : 0;
                        exportLineContent      = includeMatchLineTexts ? 1 : 0;
                    }
                    SHELLEXECUTEINFO sei = {};
                    sei.cbSize           = sizeof(SHELLEXECUTEINFO);
                    sei.lpVerb           = TEXT("open");
                    sei.lpFile           = path.c_str();
                    sei.nShow            = SW_SHOWNORMAL;
                    ShellExecuteEx(&sei);
                }
            }
        }
        break;
        case IDC_UTF8:
        {
            if (IsDlgButtonChecked(*this, IDC_UTF8))
                CheckDlgButton(*this, IDC_BINARY, BST_UNCHECKED);
        }
        break;
        case IDC_BINARY:
        {
            if (IsDlgButtonChecked(*this, IDC_BINARY))
                CheckDlgButton(*this, IDC_UTF8, BST_UNCHECKED);
        }
        break;
        case IDC_FILTER:
        {
            if (msg == EN_CHANGE)
            {
                if (!m_origItems.empty() && IsWindowVisible(GetDlgItem(*this, IDC_FILTER)))
                    SetTimer(*this, FILTERTIMER, 200, nullptr);
            }
        }
        break;
        default:
            break;
    }
    return 1;
}

void CSearchDlg::SaveWndPosition()
{
    WINDOWPLACEMENT wpl = {};
    wpl.length          = sizeof(WINDOWPLACEMENT);
    GetWindowPlacement(*this, &wpl);
    std::wstring winPosKey = L"windowpos_" + GetMonitorSetupHash();
    if (bPortable)
    {
        auto sPos = CStringUtils::Format(L"%d;%d;%d;%d;%d;%d;%d;%d;%d;%d",
                                         wpl.flags, wpl.showCmd,
                                         wpl.ptMinPosition.x, wpl.ptMinPosition.y,
                                         wpl.ptMaxPosition.x, wpl.ptMaxPosition.y,
                                         wpl.rcNormalPosition.left, wpl.rcNormalPosition.top, wpl.rcNormalPosition.right, wpl.rcNormalPosition.bottom);
        g_iniFile.SetValue(L"global", winPosKey.c_str(), sPos.c_str());
    }
    else
    {
        SHSetValue(HKEY_CURRENT_USER, L"Software\\grepWin", winPosKey.c_str(), REG_NONE, &wpl, sizeof(wpl));
    }
}

void CSearchDlg::UpdateInfoLabel()
{
    std::wstring sText;
    wchar_t      buf[1024] = {};
    if (m_searchString.empty())
    {
        if (m_selectedItems)
            swprintf_s(buf, _countof(buf), TranslatedString(hResource, IDS_INFOLABELSELEMPTY).c_str(),
                       std::format(L"{:L}", m_items.size()).c_str(),
                       std::format(L"{:L}", m_totalItems - m_searchedItems).c_str(),
                       std::format(L"{:L}", m_selectedItems).c_str());
        else
            swprintf_s(buf, _countof(buf), TranslatedString(hResource, IDS_INFOLABELEMPTY).c_str(),
                       std::format(L"{:L}", m_items.size()).c_str(),
                       std::format(L"{:L}", m_totalItems - m_searchedItems).c_str());
    }
    else
    {
        if (m_selectedItems)
            swprintf_s(buf, _countof(buf), TranslatedString(hResource, IDS_INFOLABELSEL).c_str(),
                       std::format(L"{:L}", m_searchedItems).c_str(),
                       std::format(L"{:L}", m_totalItems - m_searchedItems).c_str(),
                       std::format(L"{:L}", m_totalMatches).c_str(),
                       std::format(L"{:L}", m_items.size()).c_str(),
                       std::format(L"{:L}", m_selectedItems).c_str());
        else
            swprintf_s(buf, _countof(buf), TranslatedString(hResource, IDS_INFOLABEL).c_str(),
                       std::format(L"{:L}", m_searchedItems).c_str(),
                       std::format(L"{:L}", m_totalItems - m_searchedItems).c_str(),
                       std::format(L"{:L}", m_totalMatches).c_str(),
                       std::format(L"{:L}", m_items.size()).c_str());
    }
    sText = buf;

    SetDlgItemText(*this, IDC_SEARCHINFOLABEL, sText.c_str());
}

bool CSearchDlg::InitResultList()
{
    HWND  hListControl = GetDlgItem(*this, IDC_RESULTLIST);
    bool  filelist     = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
    DWORD exStyle      = LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP | LVS_EX_FULLROWSELECT;
    ListView_SetItemCount(hListControl, 0);

    int c = Header_GetItemCount(ListView_GetHeader(hListControl)) - 1;
    while (c >= 0)
        ListView_DeleteColumn(hListControl, c--);

    ListView_SetExtendedListViewStyle(hListControl, exStyle);
    ListView_SetImageList(hListControl, reinterpret_cast<WPARAM>(static_cast<HIMAGELIST>(CSysImageList::GetInstance())), LVSIL_SMALL);

    std::wstring sName         = TranslatedString(hResource, IDS_NAME);
    std::wstring sSize         = TranslatedString(hResource, IDS_SIZE);
    std::wstring sLine         = TranslatedString(hResource, IDS_LINE);
    std::wstring sMove         = TranslatedString(hResource, IDS_COLUMN);
    std::wstring sMatches      = TranslatedString(hResource, IDS_MATCHES);
    std::wstring sText         = TranslatedString(hResource, IDS_TEXT);
    std::wstring sPath         = TranslatedString(hResource, IDS_PATH);
    std::wstring sEncoding     = TranslatedString(hResource, IDS_ENCODING);
    std::wstring sDateModified = TranslatedString(hResource, IDS_DATEMODIFIED);
    std::wstring sExtension    = TranslatedString(hResource, IDS_FILEEXT);

    LVCOLUMN     lvc           = {};
    lvc.mask                   = LVCF_TEXT | LVCF_FMT;
    lvc.fmt                    = LVCFMT_LEFT;
    lvc.cx                     = -1;
    lvc.pszText                = const_cast<LPWSTR>(static_cast<LPCWSTR>(sName.c_str()));
    ListView_InsertColumn(hListControl, 0, &lvc);
    if (filelist)
    {
        lvc.fmt     = LVCFMT_RIGHT;
        lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sSize.c_str()));
        ListView_InsertColumn(hListControl, 1, &lvc);
        lvc.fmt     = LVCFMT_LEFT;
        lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sMatches.c_str()));
        ListView_InsertColumn(hListControl, 2, &lvc);
        lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sPath.c_str()));
        ListView_InsertColumn(hListControl, 3, &lvc);
        lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sExtension.c_str()));
        ListView_InsertColumn(hListControl, 4, &lvc);
        lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sEncoding.c_str()));
        ListView_InsertColumn(hListControl, 5, &lvc);
        lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sDateModified.c_str()));
        ListView_InsertColumn(hListControl, 6, &lvc);
    }
    else
    {
        lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sLine.c_str()));
        ListView_InsertColumn(hListControl, 1, &lvc);
        lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sMove.c_str()));
        ListView_InsertColumn(hListControl, 2, &lvc);
        lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sText.c_str()));
        ListView_InsertColumn(hListControl, 3, &lvc);
        lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sPath.c_str()));
        ListView_InsertColumn(hListControl, 4, &lvc);
    }

    ListView_SetColumnWidth(hListControl, 0, 300);
    ListView_SetColumnWidth(hListControl, 1, 50);
    ListView_SetColumnWidth(hListControl, 2, LVSCW_AUTOSIZE_USEHEADER);
    ListView_SetColumnWidth(hListControl, 3, LVSCW_AUTOSIZE_USEHEADER);
    ListView_SetColumnWidth(hListControl, 4, LVSCW_AUTOSIZE_USEHEADER);
    ListView_SetColumnWidth(hListControl, 5, LVSCW_AUTOSIZE_USEHEADER);
    ListView_SetColumnWidth(hListControl, 6, LVSCW_AUTOSIZE_USEHEADER);

    SendMessage(ListView_GetToolTips(hListControl), TTM_SETDELAYTIME, TTDT_AUTOPOP, SHRT_MAX);

    m_selectedItems = 0;

    return true;
}

bool CSearchDlg::AddFoundEntry(const CSearchInfo* pInfo, bool bOnlyListControl)
{
    if (!bOnlyListControl)
    {
        m_origItems.push_back(*pInfo);
        m_items.push_back(&m_origItems.back());
        int index    = static_cast<int>(m_origItems.size() - 1);
        int subIndex = 0;
        for (const auto& lineNumber : pInfo->matchLinesNumbers)
        {
            UNREFERENCED_PARAMETER(lineNumber);
            m_listItems.push_back({index, subIndex});
            ++subIndex;
        }
    }
    else
    {
        HWND hListControl = GetDlgItem(*this, IDC_RESULTLIST);
        bool fileList     = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
        auto count        = ListView_GetItemCount(hListControl);
        if (count != static_cast<int>(fileList ? m_items.size() : m_listItems.size()))
            ListView_SetItemCountEx(hListControl, fileList ? m_items.size() : m_listItems.size(), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    }
    return true;
}

void CSearchDlg::FillResultList()
{
    SetCursor(LoadCursor(nullptr, IDC_APPSTARTING));
    // refresh cursor
    POINT pt;
    GetCursorPos(&pt);
    SetCursorPos(pt.x, pt.y);

    bool filelist     = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
    HWND hListControl = GetDlgItem(*this, IDC_RESULTLIST);
    SendMessage(hListControl, WM_SETREDRAW, FALSE, 0);
    ListView_SetItemCountEx(hListControl, filelist ? m_items.size() : m_listItems.size(), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    AutoSizeAllColumns();
    SendMessage(hListControl, WM_SETREDRAW, TRUE, 0);
    SetCursor(LoadCursor(nullptr, IDC_ARROW));
    // refresh cursor
    GetCursorPos(&pt);
    SetCursorPos(pt.x, pt.y);

    RedrawWindow(hListControl, nullptr, nullptr, RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void CSearchDlg::ShowContextMenu(HWND hWnd, int x, int y)
{
    HWND hListControl = GetDlgItem(*this, IDC_RESULTLIST);
    if (hWnd != GetDlgItem(*this, IDC_RESULTLIST))
        return;
    bool  fileList = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
    // check if clicked on a header
    POINT pt       = {x, y};
    auto  hHeader  = ListView_GetHeader(hListControl);
    RECT  headerRc{};
    GetWindowRect(hHeader, &headerRc);
    if (PtInRect(&headerRc, pt))
    {
        int colCount   = Header_GetItemCount(hHeader);
        int clickedCol = -1;
        for (int i = 0; i < colCount; ++i)
        {
            RECT iRc{};
            Header_GetItemRect(hHeader, i, &iRc);
            MapWindowPoints(hHeader, nullptr, reinterpret_cast<LPPOINT>(&iRc), 2);
            if (PtInRect(&iRc, pt))
            {
                clickedCol = i;
                break;
            }
        }
        if (clickedCol >= 0)
        {
            HMENU hMenu = CreatePopupMenu();
            if (hMenu)
            {
                OnOutOfScope(DestroyMenu(hMenu));

                // Enable dark mode for the menu
                DarkModeHelper::EnableDarkModeForMenu(*this, m_isDarkMode);

                auto sCopyColumn    = TranslatedString(hResource, IDS_COPY_COLUMN);
                auto sCopyColumnSel = TranslatedString(hResource, IDS_COPY_COLUMN_SEL);
                AppendMenu(hMenu, MF_STRING, 1, sCopyColumn.c_str());
                if (ListView_GetSelectedCount(hListControl) > 0)
                    AppendMenu(hMenu, MF_STRING, 2, sCopyColumnSel.c_str());
                // Display the menu.
                auto cmdId = TrackPopupMenu(hMenu, TPM_RETURNCMD, pt.x, pt.y, 0, *this, nullptr);
                if (cmdId == 1 || cmdId == 2)
                {
                    int          iItem = -1;
                    std::wstring copyText;
                    auto         sReadError = TranslatedString(hResource, IDS_READERROR);
                    while ((iItem = ListView_GetNextItem(hListControl, iItem, cmdId == 1 ? LVNI_ALL : LVNI_SELECTED)) != (-1))
                    {
                        int selIndex = GetSelectedListIndex(fileList, iItem);
                        if ((selIndex < 0) || (selIndex >= static_cast<int>(m_items.size())))
                            continue;
                        if (!copyText.empty())
                            copyText += L"\r\n";
                        if (fileList)
                        {
                            const auto* pInfo = m_items[selIndex];
                            switch (clickedCol)
                            {
                                case 0: // name of the file
                                    copyText += pInfo->filePath.substr(pInfo->filePath.find_last_of('\\') + 1);
                                    break;
                                case 1: // file size
                                    if (!pInfo->folder)
                                    {
                                        wchar_t buf[1024]{};
                                        StrFormatByteSizeW(pInfo->fileSize, buf, _countof(buf));
                                        copyText += buf;
                                    }
                                    break;
                                case 2: // match count or read error
                                    if (pInfo->readError)
                                        copyText += sReadError.c_str();
                                    else if (!pInfo->exception.empty())
                                        copyText += pInfo->exception.c_str();
                                    else
                                        copyText += std::to_wstring(pInfo->matchCount);
                                    break;
                                case 3: // path
                                    if (m_searchPath.find('|') != std::wstring::npos)
                                        copyText += pInfo->filePath.substr(0, pInfo->filePath.size() - pInfo->filePath.substr(pInfo->filePath.find_last_of('\\')).size());
                                    else
                                    {
                                        auto filePart = pInfo->filePath.substr(pInfo->filePath.find_last_of('\\'));
                                        auto len      = pInfo->filePath.size() - m_searchPath.size() - filePart.size();
                                        if (len > 0)
                                            --len;
                                        if (m_searchPath.size() < pInfo->filePath.size())
                                        {
                                            auto text = pInfo->filePath.substr(m_searchPath.size() + 1, len);
                                            if (text.empty())
                                                text = L"\\.";
                                            copyText += text;
                                        }
                                        else
                                            copyText += pInfo->filePath.c_str();
                                    }
                                    break;
                                case 4: // extension of the file
                                {
                                    if (!pInfo->folder)
                                    {
                                        auto dotPos = pInfo->filePath.find_last_of('.');
                                        if (dotPos != std::wstring::npos)
                                        {
                                            if (pInfo->filePath.find('\\', dotPos) == std::wstring::npos)
                                                copyText += pInfo->filePath.substr(dotPos + 1);
                                        }
                                    }
                                }
                                break;
                                case 5: // encoding
                                    copyText += CTextFile::GetEncodingString(pInfo->encoding);
                                    break;
                                case 6: // modification date
                                {
                                    wchar_t buf[1024]{};
                                    formatDate(buf, pInfo->modifiedTime, true);
                                    copyText += buf;
                                }
                                break;
                            }
                        }
                        else
                        {
                            auto [itemsIndex, itemsSubIndex] = m_listItems[iItem];
                            const auto& item                 = m_items[itemsIndex];
                            const auto& pInfo                = item;
                            switch (clickedCol)
                            {
                                case 0: // name of the file
                                    copyText += pInfo->filePath.substr(pInfo->filePath.find_last_of('\\') + 1);
                                    break;
                                case 1: // line number
                                    copyText += std::to_wstring(pInfo->matchLinesNumbers[itemsSubIndex]);
                                    break;
                                case 2: // column number
                                    copyText += std::to_wstring(pInfo->matchColumnsNumbers[itemsSubIndex]);
                                    break;
                                case 3: // line
                                {
                                    std::wstring line;
                                    if (pInfo->matchLinesMap.contains(pInfo->matchLinesNumbers[itemsSubIndex]))
                                    {
                                        line = pInfo->matchLinesMap.at(pInfo->matchLinesNumbers[itemsSubIndex]);
                                        std::ranges::replace(line, '\n', ' ');
                                        std::ranges::replace(line, '\r', ' ');
                                    }
                                    copyText += line;
                                }
                                break;
                                case 4: // path
                                    copyText += pInfo->filePath.substr(0, pInfo->filePath.size() - pInfo->filePath.substr(pInfo->filePath.find_last_of('\\') + 1).size() - 1);
                                    break;
                            }
                        }
                    }
                    WriteAsciiStringToClipboard(copyText.c_str(), *this);
                }
            }
            return;
        }
    }

    int nCount = ListView_GetItemCount(hListControl);
    if (nCount == 0)
        return;
    CShellContextMenu                        shellMenu;
    int                                      iItem = -1;
    std::unordered_map<size_t, std::wstring> pathMap;
    std::vector<LineData>                    lines;

    while ((iItem = ListView_GetNextItem(hListControl, iItem, LVNI_SELECTED)) != (-1))
    {
        int selIndex = GetSelectedListIndex(fileList, iItem);
        if ((selIndex < 0) || (selIndex >= static_cast<int>(m_items.size())))
            continue;
        const auto& info  = m_items[selIndex];
        pathMap[selIndex] = info->filePath;
        if (!fileList)
        {
            LineData data;
            auto [itemsIndex, itemsSubIndex] = m_listItems[iItem];
            data.path                        = info->filePath;
            LineDataLine dataLine;
            if (static_cast<int>(info->matchLinesNumbers.size()) > itemsSubIndex)
            {
                dataLine.number = info->matchLinesNumbers[itemsSubIndex];
                dataLine.column = info->matchColumnsNumbers[itemsSubIndex];
            }
            if (info->matchLinesMap.contains(info->matchLinesNumbers[itemsSubIndex]))
                dataLine.text = info->matchLinesMap.at(info->matchLinesNumbers[itemsSubIndex]);
            data.lines.push_back(dataLine);
            lines.push_back(data);
        }
    }

    if (pathMap.empty())
        return;

    std::vector<CSearchInfo> vPaths;
    vPaths.reserve(pathMap.size());
    for (const auto& idx : pathMap | std::views::keys)
    {
        vPaths.push_back(*m_items[idx]);
    }
    shellMenu.SetObjects(std::move(vPaths), std::move(lines), m_searchString);

    if ((x == -1) && (y == -1))
    {
        RECT rc;
        ListView_GetItemRect(hListControl, ListView_GetSelectionMark(hListControl), &rc, LVIR_LABEL);
        pt.x = (rc.right - rc.left) / 2;
        pt.y = (rc.bottom - rc.top) / 2;
        ClientToScreen(hListControl, &pt);
    }
    shellMenu.ShowContextMenu(hListControl, pt);
}

bool CSearchDlg::PreTranslateMessage(MSG* pMsg)
{
    if (pMsg->message == WM_KEYDOWN)
    {
        HWND hListControl = GetDlgItem(*this, IDC_RESULTLIST);
        auto bCtrl        = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        auto bShift       = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        auto bAlt         = (GetKeyState(VK_MENU) & 0x8000) != 0;
        switch (pMsg->wParam)
        {
            case VK_RETURN:
            {
                if (bCtrl && bShift)
                {
                    // replace
                    DoCommand(IDC_REPLACE, 0);
                }
                else if (bShift)
                {
                    DoCommand(IDC_INVERSESEARCH, 0);
                }
                else if (bCtrl)
                {
                    // search in found files
                    DoCommand(IDC_SEARCHINFOUNDFILES, 0);
                }
                else if (GetFocus() == hListControl)
                {
                    int iItem = -1;
                    while ((iItem = ListView_GetNextItem(hListControl, iItem, LVNI_SELECTED)) != (-1))
                    {
                        NMITEMACTIVATE itemActivate = {nullptr};
                        itemActivate.hdr.code       = NM_DBLCLK;
                        itemActivate.iItem          = iItem;
                        DoListNotify(&itemActivate);
                    }
                    return true;
                }
            }
            break;
            case 'A':
            {
                if ((GetFocus() == hListControl) && bCtrl && !bShift && !bAlt)
                {
                    // select all entries
                    m_bBlockUpdate = true;
                    SendMessage(hListControl, WM_SETREDRAW, FALSE, 0);
                    int nCount = ListView_GetItemCount(hListControl);
                    for (int i = 0; i < nCount; ++i)
                    {
                        ListView_SetItemState(hListControl, i, LVIS_SELECTED, LVIS_SELECTED);
                    }
                    SendMessage(hListControl, WM_SETREDRAW, TRUE, 0);
                    m_bBlockUpdate  = false;
                    m_selectedItems = ListView_GetSelectedCount(hListControl);
                    UpdateInfoLabel();
                    return true;
                }
            }
            break;
            case 'C':
            {
                if ((GetFocus() == hListControl) && bCtrl)
                {
                    // copy all selected entries to the clipboard
                    std::wstring           clipBoardText;
                    std::set<std::wstring> uniquePaths;
                    if (bShift) // Ctrl+Shift+C : copy text of all columns
                    {
                        HWND  hHeader       = ListView_GetHeader(hListControl);
                        int   columns       = Header_GetItemCount(hHeader);
                        WCHAR buf[MAX_PATH] = {};
                        for (int i = 0; i < columns; ++i)
                        {
                            HD_ITEM hdi    = {};
                            hdi.mask       = HDI_TEXT;
                            hdi.pszText    = buf;
                            hdi.cchTextMax = _countof(buf);
                            Header_GetItem(hHeader, i, &hdi);
                            if (i > 0)
                                clipBoardText += L"\t";
                            clipBoardText += hdi.pszText;
                        }
                        clipBoardText += L"\r\n";

                        int iItem = -1;
                        while ((iItem = ListView_GetNextItem(hListControl, iItem, LVNI_SELECTED)) != (-1))
                        {
                            for (int i = 0; i < columns; ++i)
                            {
                                ListView_GetItemText(hListControl, iItem, i, buf, _countof(buf));
                                if (i > 0)
                                    clipBoardText += L"\t";
                                clipBoardText += buf;
                            }
                            clipBoardText += L"\r\n";
                        }
                    }
                    else
                    {
                        // Ctrl+C : copy file paths
                        // Ctrol+Alt+C : copy file names
                        int  iItem    = -1;
                        bool fileList = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
                        while ((iItem = ListView_GetNextItem(hListControl, iItem, LVNI_SELECTED)) != (-1))
                        {
                            int selIndex = GetSelectedListIndex(fileList, iItem);
                            if ((selIndex < 0) || (selIndex >= static_cast<int>(m_items.size())))
                                continue;
                            auto path = m_items[GetSelectedListIndex(fileList, iItem)]->filePath;
                            uniquePaths.insert(path);
                            if (bAlt)
                                path = path.substr(path.find_last_of('\\') + 1);
                            clipBoardText += path;
                            clipBoardText += L"\r\n";
                        }
                    }
                    WriteAsciiStringToClipboard(clipBoardText.c_str(), *this);
                    if (!uniquePaths.empty())
                    {
                        int nLength = 0;
                        for (auto it = uniquePaths.cbegin(); it != uniquePaths.cend(); ++it)
                        {
                            nLength += static_cast<int>(it->size());
                            nLength += 1; // '\0' separator
                        }
                        int  nBufferSize = sizeof(DROPFILES) + ((nLength + 5) * sizeof(wchar_t));
                        auto pBuffer     = std::make_unique<char[]>(nBufferSize);
                        SecureZeroMemory(pBuffer.get(), nBufferSize);
                        DROPFILES* df             = reinterpret_cast<DROPFILES*>(pBuffer.get());
                        df->pFiles                = sizeof(DROPFILES);
                        df->fWide                 = 1;
                        wchar_t* pFileNames       = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(pBuffer.get()) + sizeof(DROPFILES));
                        wchar_t* pCurrentFilename = pFileNames;

                        for (auto it = uniquePaths.cbegin(); it != uniquePaths.cend(); ++it)
                        {
                            wcscpy_s(pCurrentFilename, it->size() + 1, it->c_str());
                            pCurrentFilename += it->size();
                            *pCurrentFilename = '\0'; // separator between file names
                            pCurrentFilename++;
                        }
                        *pCurrentFilename = '\0'; // terminate array
                        pCurrentFilename++;
                        *pCurrentFilename = '\0'; // terminate array
                        STGMEDIUM medium  = {0};
                        medium.tymed      = TYMED_HGLOBAL;
                        medium.hGlobal    = GlobalAlloc(GMEM_ZEROINIT | GMEM_MOVEABLE, nBufferSize + 20);
                        if (medium.hGlobal)
                        {
                            LPVOID pMem = ::GlobalLock(medium.hGlobal);
                            if (pMem)
                            {
                                memcpy(pMem, pBuffer.get(), nBufferSize);
                                GlobalUnlock(medium.hGlobal);
                                if (OpenClipboard(*this))
                                {
                                    OnOutOfScope(
                                        CloseClipboard(););
                                    SetClipboardData(CF_HDROP, pMem);
                                }
                            }
                        }
                    }
                }
            }
            break;
            case VK_DELETE:
            {
                m_autoCompleteFilePatterns.RemoveSelected();
                m_autoCompleteExcludeDirsPatterns.RemoveSelected();
                m_autoCompleteSearchPatterns.RemoveSelected();
                m_autoCompleteReplacePatterns.RemoveSelected();
                m_autoCompleteSearchPaths.RemoveSelected();
            }
            break;
            case 'K':
            case 'S':
            case 'F':
            case 'E':
            {
                if (bCtrl && !bShift && !bAlt)
                {
                    SetFocus(GetDlgItem(*this, IDC_SEARCHTEXT));
                }
            }
            break;
            case 'L':
            {
                if (bCtrl && !bShift && !bAlt)
                {
                    SetFocus(GetDlgItem(*this, IDC_PATTERN));
                }
            }
            break;
            case 'O':
            {
                if (bCtrl && !bShift && !bAlt)
                {
                    int  iItem    = -1;
                    bool fileList = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
                    while ((iItem = ListView_GetNextItem(hListControl, iItem, LVNI_SELECTED)) != (-1))
                    {
                        int selIndex = GetSelectedListIndex(fileList, iItem);
                        if ((selIndex < 0) || (selIndex >= static_cast<int>(m_items.size())))
                            continue;
                        OpenFileAtListIndex(iItem);
                    }
                }
            }
            break;
            default:
                break;
        }
    }
    return false;
}

LRESULT CSearchDlg::ColorizeMatchResultProc(LPNMLVCUSTOMDRAW lpLVCD)
{
    switch (lpLVCD->nmcd.dwDrawStage)
    {
        case CDDS_PREPAINT: // theme hooks this stage
            return CDRF_NOTIFYITEMDRAW;
        case CDDS_ITEMPREPAINT:
            return CDRF_NOTIFYSUBITEMDRAW;
        case CDDS_ITEMPREPAINT | CDDS_SUBITEM:
            return CDRF_NOTIFYPOSTPAINT | CDRF_NEWFONT;
        case CDDS_ITEMPOSTPAINT | CDDS_SUBITEM: // use the theme color
        {
            if (lpLVCD->iSubItem == 3 && IsDlgButtonChecked(*this, IDC_RESULTFILES) != BST_CHECKED)
            {
                HDC  hdc = lpLVCD->nmcd.hdc;
                RECT rc  = lpLVCD->nmcd.rc; // lpLVCD->rcText does not work
                if (rc.top == 0)
                {
                    // hover on items
                    break;
                }

                int iRow                 = static_cast<int>(lpLVCD->nmcd.dwItemSpec);
                auto [index, subIndex]   = m_listItems[iRow];
                const CSearchInfo* pInfo = m_items[index];
                if (pInfo->encoding == CTextFile::Binary)
                {
                    break;
                }

                if (!pInfo->matchLinesMap.contains(pInfo->matchLinesNumbers[subIndex]))
                {
                    // don't have those details for large files
                    break;
                }
                int   lenText           = static_cast<int>(pInfo->matchLinesMap.at(pInfo->matchLinesNumbers[subIndex]).length());

                auto  colMatch          = pInfo->matchColumnsNumbers[subIndex] - 1;
                WCHAR textBuf[MAX_PATH] = {};
                if (colMatch + pInfo->matchLengths[subIndex] >= MAX_PATH)
                {
                    // LV_ITEM: Allows any length string to be stored as item text, only the first 259 TCHARs are displayed.
                    // 259, I counted it, not 260.
                    break;
                }

                HWND   hListControl = GetDlgItem(*this, IDC_RESULTLIST);
                LVITEM lv           = {};
                lv.iItem            = iRow;
                lv.iSubItem         = 3;
                lv.mask             = LVIF_TEXT;
                lv.pszText          = textBuf;
                if (lenText + 1 > _countof(textBuf))
                {
                    lv.cchTextMax = _countof(textBuf);
                }
                else
                {
                    lv.cchTextMax = lenText + 1;
                }
                if (ListView_GetItem(hListControl, &lv))
                {
                    LPWSTR pMatch = lv.pszText + colMatch;
                    RECT   rc2    = {0, 0, 0, 0};
                    LONG   width;

                    rc.left += 6;
                    rc.right -= 6;

                    // GetTextExtentPoint32 is not accurate sometimes.
                    DrawTextEx(hdc, lv.pszText, colMatch, &rc2, DT_CALCRECT | DT_NOPREFIX | DT_SINGLELINE, NULL);
                    width = rc2.right - rc2.left;
                    rc.left += width;
                    if (rc.left >= rc.right)
                    {
                        break;
                    }
                    DrawTextEx(hdc, pMatch, pInfo->matchLengths[subIndex], &rc2, DT_CALCRECT | DT_NOPREFIX | DT_SINGLELINE, NULL);
                    width = rc2.right - rc2.left;
                    if (rc.right > rc.left + width)
                    {
                        rc.right = rc.left + width;
                    }

                    width                 = rc.right - rc.left;
                    LONG          height  = rc.bottom - rc.top;
                    HDC           hcdc    = CreateCompatibleDC(hdc);
                    BITMAPINFO    bmi     = {{sizeof(BITMAPINFOHEADER), width, height, 1, 32, BI_RGB, static_cast<DWORD>(width * height * 4u), 0, 0, 0, 0}, {{0, 0, 0, 0}}};
                    BLENDFUNCTION blend   = {AC_SRC_OVER, 0, ThemeColors::GetHighlightAlpha(m_isDarkMode), 0};
                    HBITMAP       hBitmap = CreateDIBSection(hcdc, &bmi, DIB_RGB_COLORS, nullptr, nullptr, 0x0);
                    auto          oldBmp  = SelectObject(hcdc, hBitmap);
                    auto          brush   = CreateSolidBrush(ThemeColors::GetHighlightColor(m_isDarkMode));
                    rc2                   = {0, 0, width, height};
                    FillRect(hcdc, &rc2, brush);
                    AlphaBlend(hdc, rc.left, rc.top, width, height, hcdc, 0, 0, width, height, blend);
                    SelectObject(hcdc, oldBmp);
                    DeleteObject(brush);
                    DeleteObject(hBitmap);
                    DeleteDC(hcdc);
                }
            }
        }
        default:
            break;
    }

    return CDRF_DODEFAULT;
}

LRESULT CSearchDlg::DoListNotify(LPNMITEMACTIVATE lpNMItemActivate)
{
    if (lpNMItemActivate->hdr.code == NM_DBLCLK)
    {
        if (lpNMItemActivate->iItem >= 0)
        {
            OpenFileAtListIndex(lpNMItemActivate->iItem);
        }
    }
    else if (lpNMItemActivate->hdr.code == LVN_ODSTATECHANGED)
    {
        if (!m_bBlockUpdate)
        {
            HWND hListControl = lpNMItemActivate->hdr.hwndFrom;
            m_selectedItems   = ListView_GetSelectedCount(hListControl);
            UpdateInfoLabel();
        }
    }
    else if (lpNMItemActivate->hdr.code == LVN_ITEMCHANGED)
    {
        if ((lpNMItemActivate->uOldState & LVIS_SELECTED) || (lpNMItemActivate->uNewState & LVIS_SELECTED))
        {
            if (!m_bBlockUpdate)
            {
                HWND hListControl = lpNMItemActivate->hdr.hwndFrom;
                m_selectedItems   = ListView_GetSelectedCount(hListControl);
                UpdateInfoLabel();
            }
        }
    }
    else if (lpNMItemActivate->hdr.code == LVN_BEGINDRAG)
    {
        CDropFiles dropFiles; // class for creating DROPFILES struct

        HWND       hListControl = GetDlgItem(*this, IDC_RESULTLIST);
        int        nCount       = ListView_GetItemCount(hListControl);
        if (nCount == 0)
            return 0L;
        ;

        int  iItem    = -1;
        bool fileList = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
        while ((iItem = ListView_GetNextItem(hListControl, iItem, LVNI_SELECTED)) != (-1))
        {
            dropFiles.AddFile(m_items[GetSelectedListIndex(fileList, iItem)]->filePath);
        }

        if (dropFiles.GetCount() > 0)
        {
            dropFiles.CreateStructure(hListControl);
        }
    }
    else if (lpNMItemActivate->hdr.code == LVN_COLUMNCLICK)
    {
        // Incoming results use file indexes in their original order.
        if (m_dwThreadRunning)
            return 0;
        bool fileList = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
        if (!fileList && lpNMItemActivate->iSubItem != 0 && lpNMItemActivate->iSubItem != 1 && lpNMItemActivate->iSubItem != 4)
            return 0;
        bool sortByLine = !fileList && lpNMItemActivate->iSubItem == 1;
        m_bAscending    = sortByLine && !m_sortByLine ? true : !m_bAscending;
        m_sortByLine    = sortByLine;
        bool bDidSort   = false;
        switch (lpNMItemActivate->iSubItem)
        {
            case 0:
                if (m_bAscending)
                    std::ranges::sort(m_items, CSearchInfo::NameCompareAsc);
                else
                    std::ranges::sort(m_items, CSearchInfo::NameCompareDesc);
                bDidSort = true;
                break;
            case 1:
                if (fileList)
                {
                    if (m_bAscending)
                        std::ranges::sort(m_items, CSearchInfo::SizeCompareAsc);
                    else
                        std::ranges::sort(m_items, CSearchInfo::SizeCompareDesc);
                    bDidSort = true;
                }
                else
                {
                    SortContentByLine(true);
                    bDidSort = true;
                }
                break;
            case 2:
                if (fileList)
                {
                    if (m_bAscending)
                        std::ranges::sort(m_items, CSearchInfo::MatchesCompareAsc);
                    else
                        std::ranges::sort(m_items, CSearchInfo::MatchesCompareDesc);
                    bDidSort = true;
                }
                break;
            case 3:
                if (fileList)
                {
                    if (m_bAscending)
                        std::ranges::sort(m_items, CSearchInfo::PathCompareAsc);
                    else
                        std::ranges::sort(m_items, CSearchInfo::PathCompareDesc);
                    bDidSort = true;
                }
                break;
            case 4:
                if (fileList)
                {
                    if (m_bAscending)
                        std::ranges::sort(m_items, CSearchInfo::ExtCompareAsc);
                    else
                        std::ranges::sort(m_items, CSearchInfo::ExtCompareDesc);
                }
                else
                {
                    if (m_bAscending)
                        std::ranges::sort(m_items, CSearchInfo::PathCompareAsc);
                    else
                        std::ranges::sort(m_items, CSearchInfo::PathCompareDesc);
                }
                bDidSort = true;
                break;
            case 5:
                if (m_bAscending)
                    std::ranges::sort(m_items, CSearchInfo::EncodingCompareAsc);
                else
                    std::ranges::sort(m_items, CSearchInfo::EncodingCompareDesc);
                bDidSort = true;
                break;
            case 6:
                if (m_bAscending)
                    std::ranges::sort(m_items, CSearchInfo::ModifiedTimeCompareAsc);
                else
                    std::ranges::sort(m_items, CSearchInfo::ModifiedTimeCompareDesc);
                bDidSort = true;
                break;
            default:
                break;
        }
        if (bDidSort && !sortByLine)
        {
            m_listItems.clear();
            auto filterText = GetDlgItemText(IDC_FILTER);
            filterItemsList(filterText.get());
        }

        HWND hListControl = GetDlgItem(*this, IDC_RESULTLIST);
        SendMessage(hListControl, WM_SETREDRAW, FALSE, 0);
        ListView_SetItemCountEx(hListControl, fileList ? m_items.size() : m_listItems.size(), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);

        AutoSizeAllColumns();
        HDITEM hd    = {};
        hd.mask      = HDI_FORMAT;
        HWND hHeader = ListView_GetHeader(hListControl);
        int  iCount  = Header_GetItemCount(hHeader);
        for (int i = 0; i < iCount; ++i)
        {
            Header_GetItem(hHeader, i, &hd);
            hd.fmt &= ~(HDF_SORTDOWN | HDF_SORTUP);
            Header_SetItem(hHeader, i, &hd);
        }
        if (bDidSort)
        {
            Header_GetItem(hHeader, lpNMItemActivate->iSubItem, &hd);
            hd.fmt |= (m_bAscending ? HDF_SORTUP : HDF_SORTDOWN);
            Header_SetItem(hHeader, lpNMItemActivate->iSubItem, &hd);
        }
        SendMessage(hListControl, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(hListControl, nullptr, nullptr, RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    else if (lpNMItemActivate->hdr.code == LVN_GETINFOTIP)
    {
        bool               fileList  = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
        NMLVGETINFOTIP*    pInfoTip  = reinterpret_cast<NMLVGETINFOTIP*>(lpNMItemActivate);
        size_t             listIndex = pInfoTip->iItem;
        const CSearchInfo* pInfo     = nullptr;
        int                subIndex  = 0;

        if (fileList)
        {
            pInfo = m_items[listIndex];
        }
        else
        {
            auto [itemsIndex, itemsSubIndex] = m_listItems[listIndex];
            pInfo                            = m_items[itemsIndex];
            subIndex                         = itemsSubIndex;
        }

        std::wstring matchString = pInfo->filePath + L"\n";
        if (!pInfo->exception.empty())
        {
            matchString += pInfo->exception;
            matchString += L"\n";
        }

        std::wstring sFormat = TranslatedString(hResource, IDS_CONTEXTLINE);
        int          leftMax = static_cast<int>(pInfo->matchLinesNumbers.size());
        int          showMax = min(leftMax, subIndex + 5);
        for (; subIndex < showMax; ++subIndex)
        {
            std::wstring matchText;
            if (pInfo->matchLinesMap.contains(pInfo->matchLinesNumbers[subIndex]))
                matchText = pInfo->matchLinesMap.at(pInfo->matchLinesNumbers[subIndex]);
            CStringUtils::rtrim(matchText);
            constexpr size_t maxLineLength = 240;
            size_t           iShow         = 0;
            if (pInfo->matchColumnsNumbers[subIndex] > maxLineLength && matchText.size() > maxLineLength)
            {
                // the match is outside the line length, trim the line string so that the match
                // is inside the max line length
                iShow = pInfo->matchColumnsNumbers[subIndex] - 8;
                if (iShow + maxLineLength > matchText.size())
                    iShow = matchText.size() - maxLineLength;
            }
            if (iShow < matchText.size()) // tricky including binary files that with leading L'\x00'
            {
                auto trimmedMatchText = matchText.substr(iShow, maxLineLength);
                matchText             = (iShow > 0 ? L"..." : L"") +
                                        trimmedMatchText +
                                        (trimmedMatchText.size() < matchText.size() ? L"..." : L"");
            }
            matchString += CStringUtils::Format(sFormat.c_str(), pInfo->matchLinesNumbers[subIndex], matchText.c_str());
        }
        leftMax -= subIndex;
        if (leftMax > 0)
        {
            std::wstring sx  = TranslatedString(hResource, IDS_XMOREMATCHES);
            std::wstring ssx = CStringUtils::Format(sx.c_str(), leftMax);
            matchString += ssx;
        }
        wcsncpy_s(pInfoTip->pszText, pInfoTip->cchTextMax, matchString.c_str(), pInfoTip->cchTextMax - 1LL);
    }
    else if (lpNMItemActivate->hdr.code == LVN_GETDISPINFO)
    {
        static const std::wstring sBinary         = TranslatedString(hResource, IDS_BINARY);
        static const std::wstring sReadError      = TranslatedString(hResource, IDS_READERROR);
        static const std::wstring sRegexException = TranslatedString(hResource, IDS_REGEXEXCEPTION);

        NMLVDISPINFO*             pDispInfo       = reinterpret_cast<NMLVDISPINFO*>(lpNMItemActivate);
        LV_ITEM*                  pItem           = &(pDispInfo)->item;

        int                       iItem           = pItem->iItem;
        bool                      fileList        = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);

        if (fileList)
        {
            const auto& pInfo = m_items[iItem];
            if (pItem->mask & LVIF_TEXT)
            {
                switch (pItem->iSubItem)
                {
                    case 0: // name of the file
                        wcsncpy_s(pItem->pszText, pItem->cchTextMax, pInfo->filePath.substr(pInfo->filePath.find_last_of('\\') + 1).c_str(), pItem->cchTextMax - 1LL);
                        break;
                    case 1: // file size
                        if (!pInfo->folder)
                            StrFormatByteSizeW(pInfo->fileSize, pItem->pszText, pItem->cchTextMax);
                        break;
                    case 2: // match count or read error
                        if (pInfo->readError)
                            wcsncpy_s(pItem->pszText, pItem->cchTextMax, sReadError.c_str(), pItem->cchTextMax - 1LL);
                        else if (!pInfo->exception.empty())
                            wcsncpy_s(pItem->pszText, pItem->cchTextMax, pInfo->exception.c_str(), pItem->cchTextMax - 1LL);
                        else
                            swprintf_s(pItem->pszText, pItem->cchTextMax, L"%lld", pInfo->matchCount);
                        break;
                    case 3: // path
                        if (m_searchPath.find('|') != std::wstring::npos)
                            wcsncpy_s(pItem->pszText, pItem->cchTextMax, pInfo->filePath.substr(0, pInfo->filePath.size() - pInfo->filePath.substr(pInfo->filePath.find_last_of('\\')).size()).c_str(), pItem->cchTextMax - 1LL);
                        else
                        {
                            auto filePart = pInfo->filePath.substr(pInfo->filePath.find_last_of('\\'));
                            auto len      = pInfo->filePath.size() - m_searchPath.size() - filePart.size();
                            if (len > 0)
                                --len;
                            if (m_searchPath.size() < pInfo->filePath.size())
                            {
                                wcsncpy_s(pItem->pszText, pItem->cchTextMax, pInfo->filePath.substr(m_searchPath.size() + 1, len).c_str(), pItem->cchTextMax - 1LL);
                                if (pItem->pszText[0] == 0)
                                    wcscpy_s(pItem->pszText, pItem->cchTextMax, L"\\.");
                            }
                            else
                                wcsncpy_s(pItem->pszText, pItem->cchTextMax, pInfo->filePath.c_str(), pItem->cchTextMax - 1LL);
                        }
                        break;
                    case 4: // extension of the file
                    {
                        pItem->pszText[0] = 0;
                        if (!pInfo->folder)
                        {
                            auto dotPos = pInfo->filePath.find_last_of('.');
                            if (dotPos != std::wstring::npos)
                            {
                                if (pInfo->filePath.find('\\', dotPos) == std::wstring::npos)
                                    wcsncpy_s(pItem->pszText, pItem->cchTextMax, pInfo->filePath.substr(dotPos + 1).c_str(), pItem->cchTextMax - 1LL);
                            }
                        }
                    }
                    break;
                    case 5: // encoding
                        wcsncpy_s(pItem->pszText, pItem->cchTextMax, CTextFile::GetEncodingString(pInfo->encoding).c_str(), pItem->cchTextMax - 1LL);
                        break;
                    case 6: // modification date
                        formatDate(pItem->pszText, pInfo->modifiedTime, true);
                        break;
                    default:
                        pItem->pszText[0] = 0;
                        break;
                }
            }
            if (pItem->mask & LVIF_IMAGE)
            {
                pItem->iImage = pInfo->folder ? CSysImageList::GetInstance().GetDirIconIndex() : CSysImageList::GetInstance().GetFileIconIndex(pInfo->filePath);
            }
        }
        else
        {
            auto [itemsIndex, itemsSubIndex] = m_listItems[iItem];

            const auto& item                 = m_items[itemsIndex];
            const auto& pInfo                = item;
            if (item->encoding == CTextFile::Binary)
            {
                if (pItem->mask & LVIF_TEXT)
                {
                    switch (pItem->iSubItem)
                    {
                        case 0: // name of the file
                            wcsncpy_s(pItem->pszText, pItem->cchTextMax, pInfo->filePath.substr(pInfo->filePath.find_last_of('\\') + 1).c_str(), pItem->cchTextMax - 1LL);
                            break;
                        case 1: // binary
                            wcsncpy_s(pItem->pszText, pItem->cchTextMax, sBinary.c_str(), pItem->cchTextMax);
                            break;
                        case 4: // path
                            wcsncpy_s(pItem->pszText, pItem->cchTextMax, pInfo->filePath.substr(0, pInfo->filePath.size() - pInfo->filePath.substr(pInfo->filePath.find_last_of('\\') + 1).size() - 1).c_str(), pItem->cchTextMax - 1LL);
                            break;
                        default:
                            pItem->pszText[0] = 0;
                            break;
                    }
                }
                if (pItem->mask & LVIF_IMAGE)
                {
                    pItem->iImage = pInfo->folder ? CSysImageList::GetInstance().GetDirIconIndex() : CSysImageList::GetInstance().GetFileIconIndex(pInfo->filePath);
                }
            }
            else
            {
                if (pItem->mask & LVIF_TEXT)
                {
                    switch (pItem->iSubItem)
                    {
                        case 0: // name of the file
                            wcsncpy_s(pItem->pszText, pItem->cchTextMax, pInfo->filePath.substr(pInfo->filePath.find_last_of('\\') + 1).c_str(), pItem->cchTextMax - 1LL);
                            break;
                        case 1: // line number
                            swprintf_s(pItem->pszText, pItem->cchTextMax, L"%ld", pInfo->matchLinesNumbers[itemsSubIndex]);
                            break;
                        case 2: // column number
                            swprintf_s(pItem->pszText, pItem->cchTextMax, L"%ld", pInfo->matchColumnsNumbers[itemsSubIndex]);
                            break;
                        case 3: // line
                        {
                            std::wstring line;
                            if (pInfo->matchLinesMap.contains(pInfo->matchLinesNumbers[itemsSubIndex]))
                                line = pInfo->matchLinesMap.at(pInfo->matchLinesNumbers[itemsSubIndex]);
                            for (auto& c : line)
                            {
                                if (c == '\t')
                                    c = ' ';
                                else if (c < 32)
                                    c = c + 0x2400;
                            }
                            wcsncpy_s(pItem->pszText, pItem->cchTextMax, line.c_str(), pItem->cchTextMax - 1LL);
                        }
                        break;
                        case 4: // path
                        {
                            std::wstring pathToDisplay;
                            if (m_searchPath.find('|') != std::wstring::npos)
                            {
                                // Show full path in case of multiple search paths
                                pathToDisplay = pInfo->filePath.substr(0, pInfo->filePath.size() - pInfo->filePath.substr(pInfo->filePath.find_last_of('\\') + 1).size() - 1);
                            }
                            else
                            {
                                // Relative path
                                auto filePart = pInfo->filePath.substr(pInfo->filePath.find_last_of('\\'));
                                auto len      = pInfo->filePath.size() - m_searchPath.size() - filePart.size();
                                if (len > 0)
                                    --len;
                                if (m_searchPath.size() < pInfo->filePath.size())
                                {
                                    pathToDisplay = pInfo->filePath.substr(m_searchPath.size() + 1, len);
                                    if (pathToDisplay.empty())
                                        pathToDisplay = L"\\.";
                                }
                                else
                                    pathToDisplay = pInfo->filePath;
                            }
                            wcsncpy_s(pItem->pszText, pItem->cchTextMax, pathToDisplay.c_str(), pItem->cchTextMax - 1LL);
                        }
                        break;
                        default:
                            pItem->pszText[0] = 0;
                            break;
                    }
                }

                if (pItem->mask & LVIF_IMAGE)
                {
                    pItem->iImage = pInfo->folder ? CSysImageList::GetInstance().GetDirIconIndex() : CSysImageList::GetInstance().GetFileIconIndex(pInfo->filePath);
                }
            }
        }
    }
    else if (lpNMItemActivate->hdr.code == LVN_ODFINDITEM)
    {
        NMLVFINDITEM* pFindItem = reinterpret_cast<NMLVFINDITEM*>(lpNMItemActivate);
        if (pFindItem->lvfi.flags & LVFI_STRING)
        {
            bool fileList = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);

            auto findLen  = wcslen(pFindItem->lvfi.psz);
            if (fileList)
            {
                for (size_t i = pFindItem->iStart; i < m_items.size(); ++i)
                {
                    auto name = m_items[i]->filePath.substr(m_items[i]->filePath.find_last_of('\\') + 1);
                    ;
                    if (_wcsnicmp(name.c_str(), pFindItem->lvfi.psz, findLen) == 0)
                    {
                        return i;
                    }
                }
                if (pFindItem->lvfi.flags & LVFI_WRAP)
                {
                    size_t end = pFindItem->iStart;
                    if (end > m_items.size())
                        end = static_cast<size_t>(m_items.size());
                    for (size_t i = 0; i < end; ++i)
                    {
                        auto name = m_items[i]->filePath.substr(m_items[i]->filePath.find_last_of('\\') + 1);
                        ;
                        if (_wcsnicmp(name.c_str(), pFindItem->lvfi.psz, findLen) == 0)
                        {
                            return i;
                        }
                    }
                }
            }
            else
            {
                for (size_t i = pFindItem->iStart; i < m_listItems.size(); ++i)
                {
                    auto [itemsIndex, itemsSubIndex] = m_listItems[i];
                    auto name                        = m_items[itemsIndex]->filePath.substr(m_items[itemsIndex]->filePath.find_last_of('\\') + 1);
                    ;
                    if (_wcsnicmp(name.c_str(), pFindItem->lvfi.psz, findLen) == 0)
                    {
                        return i;
                    }
                }
                if (pFindItem->lvfi.flags & LVFI_WRAP)
                {
                    size_t end = pFindItem->iStart;
                    if (end > m_listItems.size())
                        end = static_cast<size_t>(m_listItems.size());
                    for (size_t i = 0; i < end; ++i)
                    {
                        auto [itemsIndex, itemsSubIndex] = m_listItems[i];
                        auto name                        = m_items[itemsIndex]->filePath.substr(m_items[itemsIndex]->filePath.find_last_of('\\') + 1);
                        ;
                        if (_wcsnicmp(name.c_str(), pFindItem->lvfi.psz, findLen) == 0)
                        {
                            return i;
                        }
                    }
                }
            }
        }
        return -1L;
    }
    return 0L;
}

void static OpenFileInProcess(LPWSTR lpCommandLine)
{
    STARTUPINFO         startupInfo{};
    PROCESS_INFORMATION processInfo{};
    startupInfo.cb = sizeof(STARTUPINFO);
    CreateProcess(nullptr, lpCommandLine, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startupInfo, &processInfo);
    CloseHandle(processInfo.hThread);
    CloseHandle(processInfo.hProcess);
}

void CSearchDlg::OpenFileAtListIndex(int listIndex)
{
    const CSearchInfo* pInfo    = nullptr;
    auto               subIndex = 0;

    bool               fileList = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
    if (fileList)
    {
        pInfo = m_items[listIndex];
    }
    else
    {
        auto [itemsIndex, itemsSubIndex] = m_listItems[listIndex];
        pInfo                            = m_items[itemsIndex];
        subIndex                         = itemsSubIndex;
    }

    std::wstring line = L"1";
    std::wstring move = L"0";
    if (subIndex < static_cast<int>(pInfo->matchLinesNumbers.size()) &&
        subIndex < static_cast<int>(pInfo->matchColumnsNumbers.size()))
    {
        line = std::to_wstring(pInfo->matchLinesNumbers[subIndex]);
        move = std::to_wstring(pInfo->matchColumnsNumbers[subIndex]);
    }

    {
        CRegStdString regEditorCmd(L"Software\\grepWin\\editorcmd");
        std::wstring  cmd = regEditorCmd;
        if (bPortable)
            cmd = g_iniFile.GetValue(L"global", L"editorcmd", L"");
        if (!cmd.empty() && !pInfo->readError && pInfo->encoding != CTextFile::UnicodeType::Binary)
        {
            SearchReplace(cmd, L"%line%", line);
            SearchReplace(cmd, L"%column%", move);
            SearchReplace(cmd, L"%pattern%", pInfo->searchPattern);
            SearchReplace(cmd, L"%path%", pInfo->filePath);
            OpenFileInProcess(const_cast<wchar_t*>(cmd.c_str()));
            return;
        }
    }

    size_t       dotPos = pInfo->filePath.rfind('.');
    std::wstring ext;
    if (dotPos != std::wstring::npos)
        ext = pInfo->filePath.substr(dotPos);

    DWORD bufLen = 0;
    if (SUCCEEDED(AssocQueryString(ASSOCF_INIT_DEFAULTTOSTAR, ASSOCSTR_DDECOMMAND, ext.c_str(), nullptr, nullptr, &bufLen)))
    {
        if (bufLen)
        {
            // application requires DDE to open the file:
            // since we can't do this the easy way with CreateProcess, we use ShellExecute instead
            ShellExecute(*this, nullptr, pInfo->filePath.c_str(), nullptr, nullptr, SW_SHOW);
            return;
        }
    }

    bufLen = 0;
    AssocQueryString(ASSOCF_INIT_DEFAULTTOSTAR, ASSOCSTR_COMMAND, ext.c_str(), nullptr, nullptr, &bufLen);
    if (bufLen == 0)
    {
        // fall back to using ShellExecute
        ShellExecute(*this, nullptr, pInfo->filePath.c_str(), nullptr, nullptr, SW_SHOW);
        return;
    }
    auto cmdBuf = std::make_unique<wchar_t[]>(bufLen + 1LL);
    AssocQueryString(ASSOCF_INIT_DEFAULTTOSTAR, ASSOCSTR_COMMAND, ext.c_str(), nullptr, cmdBuf.get(), &bufLen);
    std::wstring application = cmdBuf.get();
    // normalize application path
    DWORD        len         = ExpandEnvironmentStrings(application.c_str(), nullptr, 0);
    cmdBuf                   = std::make_unique<wchar_t[]>(len + 1LL);
    ExpandEnvironmentStrings(application.c_str(), cmdBuf.get(), len);
    application          = cmdBuf.get();

    // resolve parameters
    std::wstring appname = application;
    std::ranges::transform(appname, appname.begin(), ::towlower);
    std::wstring quote = L"\"";
    std::wstring params;
    std::wstring paramsSuffix;
    bool         bDontQuotePath = FALSE;

    std::wstring argHolder      = L"%1";
    size_t       holderIndex    = application.find(argHolder);
    size_t       reservedLength;
    if (holderIndex == std::wstring::npos)
    {
        reservedLength = application.length() + 1;
        application += L" %1";
    }
    else
    {
        reservedLength = holderIndex;
        if (holderIndex > 0 && application[holderIndex - 1] == L'"')
        {
            reservedLength--;
            // replace "%1" with %1
            SearchReplace(application, L"\"%1\"", argHolder);
        }
    }

    // now find out if the application which opens the file is known to us
    // and add extra params to the "%1" for better locating.
    if (appname.find(L"notepad++.exe") != std::wstring::npos)
    {
        params = CStringUtils::Format(L"-n%s -c%s ", line.c_str(), move.c_str());
    }
    else if (appname.find(L"xemacs.exe") != std::wstring::npos)
    {
        params = CStringUtils::Format(L"+%s ", line.c_str());
    }
    else if ((appname.find(L"uedit32.exe") != std::wstring::npos) || (appname.find(L"uedit64.exe") != std::wstring::npos))
    {
        // UltraEdit, `/<ln>/<cn>` covers more (old) versions than `-l<ln> -c<ln>`
        params         = quote;
        paramsSuffix   = CStringUtils::Format(L"/%s/%s\"", line.c_str(), move.c_str());
        bDontQuotePath = TRUE;
    }
    else if ((appname.find(L"notepad4.exe") != std::wstring::npos) ||
             (appname.find(L"notepad3.exe") != std::wstring::npos) ||
             (appname.find(L"notepad2.exe") != std::wstring::npos))
    {
        std::wstring match;
        if (!pInfo->matchLinesMap.empty())
        {
            // not binary
            match = pInfo->matchLinesMap.at(pInfo->matchLinesNumbers[subIndex]).substr(pInfo->matchColumnsNumbers[subIndex] - 1, pInfo->matchLengths[subIndex]);
            escapeForRegexEx(match, 1);
            if (match.length() > 32767 - 1 - 2 - 2 - 13 - pInfo->filePath.length() - reservedLength)
            {
                match.clear();
            }
        }
        params = CStringUtils::Format(L"/g %s,%s /mr \"%s\" ", line.c_str(), move.c_str(), match.c_str());
    }
    else if ((appname.find(L"bowpad.exe") != std::wstring::npos) || (appname.find(L"bowpad64.exe") != std::wstring::npos))
    {
        paramsSuffix = CStringUtils::Format(L" /line:%s", line.c_str());
    }
    else if (appname.find(L"code.exe") != std::wstring::npos)
    {
        // Visual Studio Code
        params       = L"-g ";
        paramsSuffix = CStringUtils::Format(L":%s:%s", line.c_str(), move.c_str());
    }
    else if (application.find(L"-single-argument") != std::wstring::npos)
    {
        // Chrome family: all following are path that does not need double quotes, even if there are spaces
        // https://chromium.googlesource.com/chromium/src/+/refs/heads/main/base/command_line.cc
        bDontQuotePath = TRUE;
    }

    if (bDontQuotePath)
    {
        params += pInfo->filePath;
    }
    else
    {
        params += quote + pInfo->filePath + quote;
    }
    params += paramsSuffix;

    // replace %1 with the final decorated path
    SearchReplace(application, argHolder, params);

    OpenFileInProcess(const_cast<wchar_t*>(application.c_str()));
}

bool CSearchDlg::SaveSettings()
{
    // get all the information we need from the dialog
    auto buf                  = GetDlgItemText(IDC_SEARCHPATH);
    m_searchPath              = buf.get();

    buf                       = GetDlgItemText(IDC_SEARCHTEXT);
    m_searchString            = buf.get();

    buf                       = GetDlgItemText(IDC_REPLACETEXT);
    m_replaceString           = buf.get();

    buf                       = GetDlgItemText(IDC_EXCLUDEDIRSPATTERN);
    m_excludeDirsPatternRegex = buf.get();

    buf                       = GetDlgItemText(IDC_PATTERN);
    m_patternRegex            = buf.get();

    // split the pattern string into single patterns and
    // add them to an array
    auto   pBuf               = buf.get();
    size_t pos                = 0;
    m_patterns.clear();
    do
    {
        pos            = wcscspn(pBuf, L"|");
        std::wstring s = std::wstring(pBuf, pos);
        if (!s.empty())
        {
            std::ranges::transform(s, s.begin(), ::towlower);
            m_patterns.push_back(s);
            auto endPart = s.rbegin();
            if (*endPart == '*' && s.size() > 2)
            {
                ++endPart;
                if (*endPart == '.')
                {
                    m_patterns.push_back(s.substr(0, s.size() - 2));
                }
            }
        }
        pBuf += pos;
        pBuf++;
    } while (*pBuf && (*(pBuf - 1)));

    m_bUseRegex = (IsDlgButtonChecked(*this, IDC_REGEXRADIO) == BST_CHECKED);
    if (m_bUseRegex)
    {
        // check if the regex is valid before doing the search
        if (!m_searchString.empty() && !isSearchValid())
        {
            return false;
        }
    }
    m_bUseRegexForPaths = (IsDlgButtonChecked(*this, IDC_FILEPATTERNREGEX) == BST_CHECKED);
    if (m_bUseRegexForPaths)
    {
        // check if the regex is valid before doing the search
        if (!m_patternRegex.empty() && !isFileNameMatchRegexValid())
        {
            return false;
        }
    }
    // check if the Exclude Dirs regex is valid before doing the search
    if (!m_excludeDirsPatternRegex.empty() && !isExcludeDirsRegexValid())
    {
        return false;
    }

    m_bAllSize = (IsDlgButtonChecked(*this, IDC_ALLSIZERADIO) == BST_CHECKED);

    m_lSize    = 0;
    m_sizeCmp  = 0;
    if (!m_bAllSize)
    {
        buf     = GetDlgItemText(IDC_SIZEEDIT);
        m_lSize = _wtol(buf.get());
        m_lSize *= 1024;
        m_sizeCmp = static_cast<int>(SendDlgItemMessage(*this, IDC_SIZECOMBO, CB_GETCURSEL, 0, 0));
    }
    m_bIncludeSystem     = (IsDlgButtonChecked(*this, IDC_INCLUDESYSTEM) == BST_CHECKED);
    m_bIncludeHidden     = (IsDlgButtonChecked(*this, IDC_INCLUDEHIDDEN) == BST_CHECKED);
    m_bIncludeSubfolders = (IsDlgButtonChecked(*this, IDC_INCLUDESUBFOLDERS) == BST_CHECKED);
    m_bIncludeSymLinks   = (IsDlgButtonChecked(*this, IDC_INCLUDESYMLINK) == BST_CHECKED);
    m_bIncludeBinary     = (IsDlgButtonChecked(*this, IDC_INCLUDEBINARY) == BST_CHECKED);
    m_bCreateBackup      = (IsDlgButtonChecked(*this, IDC_CREATEBACKUP) == BST_CHECKED);
    m_bKeepFileDate      = (IsDlgButtonChecked(*this, IDC_KEEPFILEDATECHECK) == BST_CHECKED);
    m_bWholeWords        = (IsDlgButtonChecked(*this, IDC_WHOLEWORDS) == BST_CHECKED);
    m_bUTF8              = (IsDlgButtonChecked(*this, IDC_UTF8) == BST_CHECKED);
    m_bForceBinary       = (IsDlgButtonChecked(*this, IDC_BINARY) == BST_CHECKED);
    m_bCaseSensitive     = (IsDlgButtonChecked(*this, IDC_CASE_SENSITIVE) == BST_CHECKED);
    m_bDotMatchesNewline = (IsDlgButtonChecked(*this, IDC_DOTMATCHNEWLINE) == BST_CHECKED);

    m_dateLimit          = 0;
    if (IsDlgButtonChecked(*this, IDC_RADIO_DATE_ALL) == BST_CHECKED)
        m_dateLimit = 0;
    if (IsDlgButtonChecked(*this, IDC_RADIO_DATE_NEWER) == BST_CHECKED)
        m_dateLimit = IDC_RADIO_DATE_NEWER - IDC_RADIO_DATE_ALL;
    if (IsDlgButtonChecked(*this, IDC_RADIO_DATE_OLDER) == BST_CHECKED)
        m_dateLimit = IDC_RADIO_DATE_OLDER - IDC_RADIO_DATE_ALL;
    if (IsDlgButtonChecked(*this, IDC_RADIO_DATE_BETWEEN) == BST_CHECKED)
        m_dateLimit = IDC_RADIO_DATE_BETWEEN - IDC_RADIO_DATE_ALL;
    SYSTEMTIME sysTime = {};
    DateTime_GetSystemtime(GetDlgItem(*this, IDC_DATEPICK1), &sysTime);
    SystemTimeToFileTime(&sysTime, &m_date1);
    DateTime_GetSystemtime(GetDlgItem(*this, IDC_DATEPICK2), &sysTime);
    SystemTimeToFileTime(&sysTime, &m_date2);
    m_showContent = IsDlgButtonChecked(*this, IDC_RESULTCONTENT) == BST_CHECKED;

    if (m_searchPath.empty())
        return false;

    if (m_bNoSaveSettings)
        return true;

    if (bPortable)
        g_iniFile.SetValue(L"global", L"searchpath", m_searchPath.c_str());
    else
        m_regSearchPath = m_searchPath;
    if (bPortable)
        g_iniFile.SetValue(L"global", L"UseRegex", m_bUseRegex ? L"1" : L"0");
    else
        m_regUseRegex = static_cast<DWORD>(m_bUseRegex);
    if (bPortable)
        g_iniFile.SetValue(L"global", L"UseFileMatchRegex", m_bUseRegexForPaths ? L"1" : L"0");
    else
        m_regUseRegexForPaths = static_cast<DWORD>(m_bUseRegexForPaths);

    if (bPortable)
        g_iniFile.SetValue(L"global", L"AllSize", m_bAllSize ? L"1" : L"0");
    else
        m_regAllSize = static_cast<DWORD>(m_bAllSize);

    if (bPortable)
        g_iniFile.SetValue(L"global", L"Size", CStringUtils::Format(L"%I64u", m_lSize / 1024).c_str());
    else
        m_regSize = CStringUtils::Format(L"%I64u", m_lSize / 1024).c_str();

    if (bPortable)
        g_iniFile.SetValue(L"global", L"SizeCombo", CStringUtils::Format(L"%d", m_sizeCmp).c_str());
    else
        m_regSizeCombo = m_sizeCmp;

    if (bPortable)
    {
        g_iniFile.SetValue(L"global", L"IncludeSystem", m_bIncludeSystem ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"IncludeHidden", m_bIncludeHidden ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"IncludeSubfolders", m_bIncludeSubfolders ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"IncludeSymLinks", m_bIncludeSymLinks ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"IncludeBinary", m_bIncludeBinary ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"CreateBackup", m_bCreateBackup ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"KeepFileDate", m_bKeepFileDate ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"WholeWords", m_bWholeWords ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"UTF8", m_bUTF8 ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"Binary", m_bForceBinary ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"CaseSensitive", m_bCaseSensitive ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"DotMatchesNewline", m_bDotMatchesNewline ? L"1" : L"0");
        g_iniFile.SetValue(L"global", L"pattern", m_patternRegex.c_str());
        g_iniFile.SetValue(L"global", L"ExcludeDirsPattern", m_excludeDirsPatternRegex.c_str());
        g_iniFile.SetValue(L"global", L"DateLimit", std::to_wstring(m_dateLimit).c_str());
        g_iniFile.SetValue(L"global", L"Date1Low", std::to_wstring(m_date1.dwLowDateTime).c_str());
        g_iniFile.SetValue(L"global", L"Date1High", std::to_wstring(m_date1.dwHighDateTime).c_str());
        g_iniFile.SetValue(L"global", L"Date2Low", std::to_wstring(m_date2.dwLowDateTime).c_str());
        g_iniFile.SetValue(L"global", L"Date2High", std::to_wstring(m_date2.dwHighDateTime).c_str());
        if (!m_showContentSet)
            g_iniFile.SetValue(L"global", L"showcontent", m_showContent ? L"1" : L"0");
    }
    else
    {
        m_regIncludeSystem      = static_cast<DWORD>(m_bIncludeSystem);
        m_regIncludeHidden      = static_cast<DWORD>(m_bIncludeHidden);
        m_regIncludeSubfolders  = static_cast<DWORD>(m_bIncludeSubfolders);
        m_regIncludeSymLinks    = static_cast<DWORD>(m_bIncludeSymLinks);
        m_regIncludeBinary      = static_cast<DWORD>(m_bIncludeBinary);
        m_regCreateBackup       = static_cast<DWORD>(m_bCreateBackup);
        m_regKeepFileDate       = static_cast<DWORD>(m_bKeepFileDate);
        m_regWholeWords         = static_cast<DWORD>(m_bWholeWords);
        m_regUTF8               = static_cast<DWORD>(m_bUTF8);
        m_regBinary             = static_cast<DWORD>(m_bForceBinary);
        m_regCaseSensitive      = static_cast<DWORD>(m_bCaseSensitive);
        m_regDotMatchesNewline  = static_cast<DWORD>(m_bDotMatchesNewline);
        m_regPattern            = m_patternRegex;
        m_regExcludeDirsPattern = m_excludeDirsPatternRegex;
        m_regDateLimit          = m_dateLimit;
        m_regDate1Low           = m_date1.dwLowDateTime;
        m_regDate1High          = m_date1.dwHighDateTime;
        m_regDate2Low           = m_date2.dwLowDateTime;
        m_regDate2High          = m_date2.dwHighDateTime;
        if (!m_showContentSet)
            m_regShowContent = m_showContent;
    }

    SaveWndPosition();

    return true;
}

// matches the whole of the input
bool grepWinMatchI(const std::wstring& theRegex, const wchar_t* pText)
{
    try
    {
        boost::wregex  expression = boost::wregex(theRegex, boost::regex::normal | boost::regbase::icase);
        boost::wcmatch whatc;
        if (boost::regex_match(pText, whatc, expression))
        {
            return true;
        }
    }
    catch (const std::exception&)
    {
    }
    return false;
}

/* rules:
    1. treat dir as special file
    2. no limits on user specified files
    3. search empty means counting only mode
    4. real search/replace does not check dir size nor date
*/
DWORD CSearchDlg::SearchThread()
{
    ProfileTimer              profile(L"SearchThread");

    // split the path string into single paths and
    // add them to an array
    const auto*               pBufSearchPath = m_searchPath.c_str();
    size_t                    pos            = 0;
    std::vector<std::wstring> pathVector;
    do
    {
        pos            = wcscspn(pBufSearchPath, L"|");
        std::wstring s = std::wstring(pBufSearchPath, pos);
        // pre-cleaned for history
        if (!s.empty() && PathFileExists(s.c_str()))
        {
            if (s.size() == 2 && s[1] == L':')
                s += L'\\'; // ensure root paths have a backslash
            pathVector.push_back(s);
        }
        pBufSearchPath += pos;
        pBufSearchPath++;
    } while (*pBufSearchPath && (*(pBufSearchPath - 1)));

    if (!m_bUseRegex)
    {
        if (!m_searchString.empty())
        {
            escapeForRegexEx(m_searchString, 0);
            SearchReplace(m_searchString, L"\r\n", L"(?:\\n|\\r|\\r\\n)"); // multi-line
        }
        if (m_bReplace && !m_replaceString.empty())
        {
            escapeForReplaceText(m_replaceString);
        }
    }

    // a replace always has to work on whole files
    m_searchSizeLimit = m_bReplace ? 0 : GetSearchSizeLimit();

    SendMessage(*this, SEARCH_START, 0, 0);

    // use a thread pool:
    // use 2 threads less than processors are available,
    // because we already have two threads in use:
    // the UI thread and this one.
    auto hardwareConcurrency = std::thread::hardware_concurrency();
    if (hardwareConcurrency < 2)
        hardwareConcurrency = 2;
    ThreadPool tp(max(hardwareConcurrency - 2, 1));

    bool       bCountingOnly = m_searchString.empty();

    for (const auto& cSearchPath : pathVector)
    {
        bool         searchRootIsDir;
        std::wstring searchRoot;
        if (PathIsDirectory(cSearchPath.c_str()))
        {
            searchRootIsDir = true;
            searchRoot      = cSearchPath;
        }
        else
        {
            searchRootIsDir = false;
            searchRoot      = cSearchPath.substr(0, cSearchPath.find_last_of('\\'));
        }

        CDirFileEnum fileEnumerator(cSearchPath.c_str());
        if (!m_bIncludeSymLinks)
            fileEnumerator.SetAttributesToIgnore(FILE_ATTRIBUTE_REPARSE_POINT);
        bool         bRecurse     = searchRootIsDir && m_bIncludeSubfolders;
        bool         bIsDirectory = false;
        std::wstring sPath;

        while ((fileEnumerator.NextFile(sPath, &bIsDirectory, bRecurse)) && !m_cancelled)
        {
            {
                std::lock_guard<std::mutex> lock(m_backupAndTempFilesMutex);
                if (m_backupAndTempFiles.contains(sPath))
                    continue;
            }

            const WIN32_FIND_DATA* pFindData    = fileEnumerator.GetFileInfo();
            FILETIME               fileTime     = pFindData->ftLastWriteTime;
            uint64_t               fullFileSize = (static_cast<uint64_t>(pFindData->nFileSizeHigh) << 32) | pFindData->nFileSizeLow;

            bool                   bSearch      = true;

            if (searchRootIsDir)
            {
                bSearch = (m_bIncludeHidden || ((pFindData->dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) == 0)) &&
                          (m_bIncludeSystem || ((pFindData->dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) == 0));
                if (bSearch)
                {
                    if (bIsDirectory)
                    {
                        if (m_bIncludeSubfolders)
                        {
                            // dir not excluded
                            bSearch = m_excludeDirsPatternRegex.empty();
                            if (!bSearch)
                            {
                                bool bExcluded = grepWinMatchI(m_excludeDirsPatternRegex, pFindData->cFileName) ||
                                                 grepWinMatchI(m_excludeDirsPatternRegex, sPath.c_str());
                                if (!bExcluded)
                                {
                                    std::wstring relPath = sPath.substr(cSearchPath.size() + 1);
                                    if (relPath.find(L'\\') != std::wstring::npos)
                                    {
                                        bExcluded = grepWinMatchI(m_excludeDirsPatternRegex, relPath.c_str());
                                    }
                                }
                                bSearch = !bExcluded;
                            }
                        }
                        else
                        {
                            bSearch = false;
                        }
                        bRecurse = bSearch;
                        if (bSearch && !m_patternRegex.empty())
                        {
                            bSearch = MatchPath(sPath.c_str());
                        }
                    }
                    else
                    {
                        // name match
                        bSearch  = MatchPath(sPath.c_str());
                        bRecurse = false;
                    }

                    if (bSearch && (!bIsDirectory || bCountingOnly))
                    {
                        if (!m_bAllSize)
                        {
                            switch (m_sizeCmp)
                            {
                                case 0: // less than
                                    bSearch &= fullFileSize < m_lSize;
                                    break;
                                case 1: // equal
                                    bSearch &= fullFileSize == m_lSize;
                                    break;
                                case 2: // greater than
                                    bSearch &= fullFileSize > m_lSize;
                                    break;
                                default:
                                    break;
                            }
                        }
                        if (bSearch)
                        {
                            switch (m_dateLimit + IDC_RADIO_DATE_ALL)
                            {
                                default:
                                case IDC_RADIO_DATE_ALL:
                                    break;
                                case IDC_RADIO_DATE_NEWER:
                                    bSearch &= CompareFileTime(&fileTime, &m_date1) >= 0;
                                    break;
                                case IDC_RADIO_DATE_OLDER:
                                    bSearch &= CompareFileTime(&fileTime, &m_date1) <= 0;
                                    break;
                                case IDC_RADIO_DATE_BETWEEN:
                                    bSearch &= CompareFileTime(&fileTime, &m_date1) >= 0 &&
                                               CompareFileTime(&fileTime, &m_date2) <= 0;
                                    break;
                            }
                        }
                    }
                }
                else
                {
                    bRecurse = false;
                }
            }

            if (bSearch)
            {
                CSearchInfo sInfo(sPath);
                sInfo.modifiedTime = fileTime;
                sInfo.folder       = bIsDirectory;
                sInfo.fileSize     = fullFileSize;
                if (bCountingOnly)
                {
                    SendMessage(*this, SEARCH_FOUND, 1, reinterpret_cast<LPARAM>(&sInfo));
                    SendMessage(*this, SEARCH_PROGRESS, 1, 0);
                }
                else if (!bIsDirectory)
                {
                    auto searchFn = [=]() {
                        SearchFile(sInfo, searchRoot);
                    };
                    searchFn();
                    // tp.enqueueWait(searchFn);
                }
            }
            else if (!bIsDirectory || (bCountingOnly && m_patternRegex.empty()))
            {
                SendMessage(*this, SEARCH_PROGRESS, 0, 0);
            }
        }
    }

    tp.waitFinished();
    SendMessage(*this, SEARCH_END, 0, 0);
    m_dwThreadRunning = false;

    // refresh cursor
    POINT pt;
    GetCursorPos(&pt);
    SetCursorPos(pt.x, pt.y);

    PostMessage(m_hwnd, WM_GREPWIN_THREADEND, 0, 0);

    return 0L;
}

void CSearchDlg::SetSearchPath(const std::wstring& path)
{
    m_searchPath = path;
    SearchReplace(m_searchPath, L"/", L"\\");
}

void CSearchDlg::SetFileMask(const std::wstring& mask, bool reg)
{
    m_patternRegex      = mask;
    m_bUseRegexForPaths = reg;
    m_patternRegexC     = true;
}

void CSearchDlg::SetDirExcludeRegexMask(const std::wstring& mask)
{
    m_excludeDirsPatternRegex  = mask;
    m_excludeDirsPatternRegexC = true;
}

void CSearchDlg::SetUseRegex(bool reg)
{
    m_bUseRegex  = reg;
    m_bUseRegexC = true;
}

void CSearchDlg::SetPreset(const std::wstring& preset)
{
    CBookmarks bookmarks;
    bookmarks.Load();
    auto bk = bookmarks.GetBookmark(preset);
    if (bk.Name == preset)
    {
        auto removeQuotes = [](std::wstring& str) {
            if (!str.empty())
            {
                if (str[0] == '"')
                    str = str.substr(1);
                if (!str.empty())
                {
                    if (str[str.size() - 1] == '"')
                        str = str.substr(0, str.size() - 1);
                }
            }
        };
        m_searchString            = bk.Search;
        m_replaceString           = bk.Replace;
        m_bUseRegex               = bk.UseRegex;
        m_bCaseSensitive          = bk.CaseSensitive;
        m_bDotMatchesNewline      = bk.DotMatchesNewline;
        m_bCreateBackup           = bk.Backup;
        m_bKeepFileDate           = bk.KeepFileDate;
        m_bWholeWords             = bk.WholeWords;
        m_bUTF8                   = bk.Utf8;
        m_bForceBinary            = bk.Binary;
        m_bIncludeSystem          = bk.IncludeSystem;
        m_bIncludeSubfolders      = bk.IncludeFolder;
        m_bIncludeSymLinks        = bk.IncludeSymLinks;
        m_bIncludeHidden          = bk.IncludeHidden;
        m_bIncludeBinary          = bk.IncludeBinary;
        m_excludeDirsPatternRegex = bk.ExcludeDirs;
        m_patternRegex            = bk.FileMatch;
        m_bUseRegexForPaths       = bk.FileMatchRegex;
        if (!bk.Path.empty())
            m_searchPath = bk.Path;

        m_bIncludeSystemC          = true;
        m_bIncludeHiddenC          = true;
        m_bIncludeSubfoldersC      = true;
        m_bIncludeSymLinksC        = true;
        m_bIncludeBinaryC          = true;
        m_bCreateBackupC           = true;
        m_bCreateBackupInFoldersC  = true;
        m_bKeepFileDateC           = true;
        m_bWholeWordsC             = true;
        m_bUTF8C                   = true;
        m_bCaseSensitiveC          = true;
        m_bDotMatchesNewlineC      = true;
        m_patternRegexC            = true;
        m_excludeDirsPatternRegexC = true;

        removeQuotes(m_searchString);
        removeQuotes(m_replaceString);
        removeQuotes(m_excludeDirsPatternRegex);
        removeQuotes(m_patternRegex);
    }
}

void CSearchDlg::SetCaseSensitive(bool bSet)
{
    m_bCaseSensitiveC = true;
    m_bCaseSensitive  = bSet;
}

void CSearchDlg::SetMatchesNewline(bool bSet)
{
    m_bDotMatchesNewlineC = true;
    m_bDotMatchesNewline  = bSet;
}

void CSearchDlg::SetCreateBackups(bool bSet)
{
    m_bCreateBackupC         = true;
    m_bCreateBackup          = bSet;
    m_bConfirmationOnReplace = false;
}

void CSearchDlg::SetCreateBackupsInFolders(bool bSet)
{
    m_bCreateBackupInFoldersC = true;
    m_bCreateBackupInFolders  = bSet;
    SetCreateBackups(bSet);
}

void CSearchDlg::SetKeepFileDate(bool bSet)
{
    m_bKeepFileDateC = true;
    m_bKeepFileDate  = bSet;
}

void CSearchDlg::SetWholeWords(bool bSet)
{
    m_bWholeWordsC = true;
    m_bWholeWords  = bSet;
}

void CSearchDlg::SetUTF8(bool bSet)
{
    m_bUTF8C       = true;
    m_bUTF8        = bSet;
    m_bForceBinary = false;
}

void CSearchDlg::SetBinary(bool bSet)
{
    m_bUTF8C       = true;
    m_bForceBinary = bSet;
    m_bUTF8        = false;
}

void CSearchDlg::SetSize(uint64_t size, int cmp)
{
    m_bSizeC   = true;
    m_lSize    = size;
    m_sizeCmp  = cmp;
    m_bAllSize = (size == static_cast<uint64_t>(-1));
}

void CSearchDlg::SetIncludeSystem(bool bSet)
{
    m_bIncludeSystemC = true;
    m_bIncludeSystem  = bSet;
}

void CSearchDlg::SetIncludeHidden(bool bSet)
{
    m_bIncludeHiddenC = true;
    m_bIncludeHidden  = bSet;
}

void CSearchDlg::SetIncludeSubfolders(bool bSet)
{
    m_bIncludeSubfoldersC = true;
    m_bIncludeSubfolders  = bSet;
}

void CSearchDlg::SetIncludeSymLinks(bool bSet)
{
    m_bIncludeSymLinksC = true;
    m_bIncludeSymLinks  = bSet;
}

void CSearchDlg::SetIncludeBinary(bool bSet)
{
    m_bIncludeBinaryC = true;
    m_bIncludeBinary  = bSet;
}

void CSearchDlg::SetDateLimit(int dateLimit, FILETIME t1, FILETIME t2)
{
    m_bDateLimitC = true;
    m_dateLimit   = dateLimit;
    m_date1       = t1;
    m_date2       = t2;
}

bool CSearchDlg::MatchPath(LPCTSTR pathBuf) const
{
    if (m_patterns.empty())
        return true;

    bool        bPattern = false;
    // find start of pathname
    const auto* pName    = wcsrchr(pathBuf, '\\');
    if (pName == nullptr)
        pName = pathBuf;
    else
        pName++; // skip the last '\\' char
    if (m_bUseRegexForPaths)
    {
        if (grepWinMatchI(m_patternRegex, pName))
            bPattern = true;
        // for a regex check, also test with the full path
        else if (grepWinMatchI(m_patternRegex, pathBuf))
            bPattern = true;
    }
    else
    {
        if (m_patterns[0].size() && (m_patterns[0][0] == '-'))
            bPattern = true;

        std::wstring fName = pName;
        std::ranges::transform(fName, fName.begin(), ::towlower);

        for (const auto& pattern : m_patterns)
        {
            if (!pattern.empty() && pattern.at(0) == '-')
                bPattern = bPattern && !wcswildcmp(&(pattern)[1], fName.c_str());
            else
                bPattern = bPattern || wcswildcmp(pattern.c_str(), fName.c_str());
        }
    }
    return bPattern;
}

std::wstring CSearchDlg::BackupFile(const std::wstring& destParentDir, const std::wstring& filePath, bool bMove)
{
    std::wstring backupFile;
    bool         backupInFolder = bPortable
                                      ? (_wtoi(g_iniFile.GetValue(L"settings", L"backupinfolder", L"0")) != 0)
                                      : (static_cast<DWORD>(m_regBackupInFolder) != 0);
    if (backupInFolder)
    {
        std::wstring backupFolder = destParentDir + L"\\grepWin_backup\\";
        backupFolder += filePath.substr(destParentDir.size() + 1);
        backupFolder = CPathUtils::GetParentDirectory(backupFolder);
        CPathUtils::CreateRecursiveDirectory(backupFolder);
        backupFile = backupFolder + L"\\" + CPathUtils::GetFileName(filePath);
    }
    else
    {
        backupFile = filePath + L".bak";
    }
    SetFileAttributes(backupFile.c_str(), 0);
    bool bOk = false;
    if (bMove)
    {
        bOk = MoveFileEx(filePath.c_str(), backupFile.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    else
    {
        bOk = CopyFile(filePath.c_str(), backupFile.c_str(), FALSE);
    }
    if (!bOk)
    {
        return L"";
    }
    {
        std::lock_guard<std::mutex> lock(m_backupAndTempFilesMutex);
        m_backupAndTempFiles.insert(backupFile);
    }

    return backupFile;
}

int CSearchDlg::AdoptTempResultFile(CSearchInfo& sInfo, const std::wstring& searchRoot, const std::wstring& tempFilePath)
{
    FILETIME creationTime{};
    FILETIME lastAccessTime{};
    FILETIME lastWriteTime{};
    if (m_bKeepFileDate)
    {
        HANDLE hFile = CreateFile(sInfo.filePath.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (hFile == INVALID_HANDLE_VALUE)
        {
            return -1;
        }
        bool bOk = GetFileTime(hFile, &creationTime, &lastAccessTime, &lastWriteTime);
        CloseHandle(hFile);
        if (!bOk)
        {
            return -1;
        }
    }
    DWORD origAttributes = GetFileAttributes(sInfo.filePath.c_str());
    bool  bIsShr         = (origAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)) != 0;
    if (bIsShr)
    {
        SetFileAttributes(sInfo.filePath.c_str(), 0);
    }
    if (m_bCreateBackup && !sInfo.hasBackedup)
    {
        if (BackupFile(searchRoot, sInfo.filePath, true).empty())
        {
            return -1;
        }
        sInfo.hasBackedup = true;
    }
    if (!MoveFileEx(tempFilePath.c_str(), sInfo.filePath.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        return -1;
    }
    if (m_bKeepFileDate)
    {
        int countDown = 5;
        do
        {
            HANDLE hFile = CreateFile(sInfo.filePath.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            bool   bOk   = hFile != INVALID_HANDLE_VALUE;
            if (bOk)
            {
                // The NTFS file system delays updates to the last access time for a file by up to 1 hour after the last access.
                bOk = SetFileTime(hFile, &creationTime, &lastAccessTime, &lastWriteTime);
                CloseHandle(hFile);
            }
            if (bOk)
            {
                break;
            }
            else
            {
                Sleep(50);
            }
            --countDown;
        } while (countDown > 0);
        // if (countDown <= 0), main change has been made, still return succeeded.
    }
    if (bIsShr)
    {
        SetFileAttributes(sInfo.filePath.c_str(), origAttributes);
    }

    return 1;
}

int CSearchDlg::SearchOnTextFile(CSearchInfo& sInfo, const std::wstring& searchRoot, const std::wstring& searchExpression, const std::wstring& replaceExpression, UINT syntaxFlags, UINT matchFlags, CTextFile& textFile)
{
    int          nFound = 0;

    std::wstring expr   = searchExpression;
    if (!m_bUseRegex && m_bWholeWords)
    {
        expr = L"\\b" + expr + L"\\b";
    }

    std::wstring::const_iterator start, end;
    start = textFile.GetFileString().begin();
    end   = textFile.GetFileString().end();
    boost::match_results<std::wstring::const_iterator> whatC;
    boost::wregex                                      wRegEx       = boost::wregex(expr, syntaxFlags);
    boost::match_flag_type                             mFlags       = static_cast<boost::match_flag_type>(matchFlags);

    size_t                                             count        = textFile.GetFileString().size();
    size_t                                             remainder    = count % (SEARCHBLOCKSIZE / 2);
    std::wstring::const_iterator                       startIter    = start;
    std::wstring::const_iterator                       blockEnd     = start + remainder;

    std::wstring                                       filePathTemp = sInfo.filePath + L".grepwinreplaced";
    RegexReplaceFormatter<wchar_t>                     replaceFmt(replaceExpression);
    std::wstring                                       replaced;
    auto                                               replacedIter = std::back_inserter(replaced);
    if (m_bReplace) // synchronize Replace and Search for cancellation and reducing repetitive work on huge files
    {
        {
            std::lock_guard<std::mutex> lock(m_backupAndTempFilesMutex);
            m_backupAndTempFiles.insert(filePathTemp);
        }
        replaceFmt.SetReplacePair(L"${filepath}", sInfo.filePath);
        std::wstring fileNameFullW = sInfo.filePath.substr(sInfo.filePath.find_last_of('\\') + 1);
        auto         dotPosW       = fileNameFullW.find_last_of('.');
        if (dotPosW != std::string::npos)
        {
            std::wstring filename = fileNameFullW.substr(0, dotPosW);
            replaceFmt.SetReplacePair(L"${filename}", filename);
            if (fileNameFullW.size() > dotPosW)
            {
                std::wstring fileExt = fileNameFullW.substr(dotPosW + 1);
                replaceFmt.SetReplacePair(L"${fileext}", fileExt);
            }
        }
    }
    do
    {
        while (!m_cancelled && (startIter < blockEnd))
        {
            if (regex_search(startIter, blockEnd, whatC, wRegEx, mFlags, start))
            {
                nFound++;
                if (m_bNotSearch)
                    break;
                if (m_bReplace)
                {
                    // Regex is more resource-intensive.
                    replaced.append(startIter, whatC[0].first);
                    whatC.format(replacedIter, std::ref(replaceFmt), mFlags);
                }
                startIter = whatC[0].second;
                if (startIter == whatC[0].first) // ^$
                {
                    if (startIter < blockEnd)
                    {
                        if (m_bReplace)
                            replaced.push_back(*startIter); // the next match starts behind this char
                        ++startIter;
                    }
                }
            }
            else
            {
                // no found in this block
                if (m_bReplace)
                    replaced.append(startIter, blockEnd);
                startIter = blockEnd;
                break;
            }
            //
            mFlags |= boost::match_prev_avail;
            mFlags |= boost::match_not_bob;
            //
            long posMatchHead = static_cast<long>(whatC[0].first - textFile.GetFileString().begin());
            long posMatchTail = static_cast<long>(whatC[0].second - textFile.GetFileString().begin());
            if (whatC[0].first < whatC[0].second) // m[0].second is not part of the match
                --posMatchTail;
            long lineStart = textFile.LineFromPosition(posMatchHead);
            long lineEnd   = textFile.LineFromPosition(posMatchTail);
            long colMatch  = textFile.ColumnFromPosition(posMatchHead, lineStart);
            long lenMatch  = static_cast<long>(whatC[0].length());
            if (m_bCaptureSearch)
            {
                if (!sInfo.matchLinesMap.contains(lineStart))
                {
                    auto out                       = whatC.format(m_replaceString, mFlags);
                    sInfo.matchLinesMap[lineStart] = out;
                }
                sInfo.matchLinesNumbers.push_back(lineStart);
                sInfo.matchColumnsNumbers.push_back(colMatch);
                sInfo.matchLengths.push_back(static_cast<long>(sInfo.matchLinesMap.at(lineStart).length()));
            }
            else
            {
                for (long l = lineStart; l <= lineEnd; ++l)
                {
                    if (!sInfo.matchLinesMap.contains(l))
                    {
                        auto sLine             = textFile.GetLineString(l);
                        sInfo.matchLinesMap[l] = sLine;
                    }
                    const auto& sLine        = sInfo.matchLinesMap.at(l);
                    long        lenLineMatch = static_cast<long>(sLine.length()) - colMatch + 1;
                    if (lenMatch < lenLineMatch)
                        lenLineMatch = lenMatch;

                    sInfo.matchLinesNumbers.push_back(l);
                    sInfo.matchColumnsNumbers.push_back(colMatch);
                    sInfo.matchLengths.push_back(lenLineMatch);
                    if (lenMatch > lenLineMatch)
                    {
                        colMatch = 1;
                        lenMatch -= lenLineMatch;
                    }
                }
            }
            ++sInfo.matchCount;
        }
        if (m_bNotSearch && nFound > 0)
            break;
        if (blockEnd < end)
            blockEnd += SEARCHBLOCKSIZE / 2;
        else
            break;
    } while (!m_cancelled);

    if (!m_bReplace || m_cancelled || nFound == 0)
    {
        return nFound;
    }

    textFile.SetFileContent(replaced);
    if (!textFile.Save(filePathTemp.c_str(), false))
    {
        return -1;
    }

    if (AdoptTempResultFile(sInfo, searchRoot, filePathTemp) <= 0)
    {
        return -1;
    }

    return nFound;
}

namespace
{
std::wstring utf16Swap(const std::wstring& str)
{
    std::wstring swapped = str;
    for (size_t i = 0; i < swapped.length(); ++i)
    {
        swapped[i] = swapped[i] << 8 | (swapped[i] >> 8 & 0xff);
    }
    return swapped;
}

std::wstring DecodeUtf16Data(const char* data, size_t size, bool bigEndian, bool misaligned, bool stripBom)
{
    const size_t offset = misaligned ? 1 : 0;
    if (size <= offset)
        return {};

    const size_t count = (size - offset) / sizeof(wchar_t);
    std::wstring text;
    text.reserve(count);
    for (size_t i = 0; i < count; ++i)
    {
        auto first  = static_cast<unsigned char>(data[offset + i * 2]);
        auto second = static_cast<unsigned char>(data[offset + i * 2 + 1]);
        if (!bigEndian)
            std::swap(first, second);
        text.push_back(static_cast<wchar_t>((first << 8) | second));
    }
    if (stripBom && !text.empty() && text.front() == 0xFEFF)
        text.erase(text.begin());
    return text;
}

std::wstring DecodeMultibyteData(const char* data, size_t size, UINT codePage, bool stripBom)
{
    if (size == 0 || size > static_cast<size_t>(INT_MAX))
        return {};

    int len = MultiByteToWideChar(codePage, 0, data, static_cast<int>(size), nullptr, 0);
    if (len <= 0)
        return {};

    std::wstring text(static_cast<size_t>(len), L'\0');
    len = MultiByteToWideChar(codePage, 0, data, static_cast<int>(size), text.data(), len);
    if (len <= 0)
        return {};
    text.resize(static_cast<size_t>(len));
    if (stripBom && !text.empty() && text.front() == 0xFEFF)
        text.erase(text.begin());
    return text;
}

// gives access to the encoding detection for data that is only the start of a file
class CTextFileStart : public CTextFile
{
public:
    UnicodeType GetTypeOf(std::string& data, __int64 fileSize) const
    {
        // the detection takes an odd size as a sign that the file is not UTF-16
        auto size = static_cast<int>(data.size());
        if (size > 0 && (size % 2) != (fileSize % 2))
            --size;
        return CheckUnicodeType(reinterpret_cast<BYTE*>(data.data()), size);
    }
};

int GetNullbyteCountForBinary(__int64 size)
{
    const auto nNullCount = bPortable ? _wtoi(g_iniFile.GetValue(L"settings", L"nullbytes", L"0"))
                                      : static_cast<int>(static_cast<DWORD>(CRegStdDWORD(L"Software\\grepWin\\nullbytes", 0)));
    if (nNullCount <= 0)
        return 0;
    constexpr __int64 oneMB = 1024 * 1024;
    return nNullCount * (static_cast<int>(size / oneMB) + 1);
}

bool ReadFileStart(const std::wstring& path, uint64_t size, std::string& data)
{
    // same handling of long paths as in CTextFile::Load()
    const bool         isUnc    = path.starts_with(L"\\\\");
    const std::wstring longPath = isUnc ? L"\\\\?\\UNC" + path.substr(1) : L"\\\\?\\" + path;
    CAutoFile          hFile    = CreateFile(longPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                             nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (!hFile)
        return false;

    try
    {
        data.resize(static_cast<size_t>(size));
    }
    catch (const std::exception&)
    {
        return false;
    }
    DWORD bytesRead = 0;
    if (!ReadFile(hFile, data.data(), static_cast<DWORD>(data.size()), &bytesRead, nullptr))
        return false;
    data.resize(bytesRead);
    return true;
}

// returns the size of the data without a UTF-8 sequence at the end that got cut in the middle
size_t SizeWithoutIncompleteUtf8(const std::string& data)
{
    size_t pos      = data.size();
    size_t trailing = 0;
    while (pos > 0 && trailing < 3 && (static_cast<unsigned char>(data[pos - 1]) & 0xC0) == 0x80)
    {
        --pos;
        ++trailing;
    }
    if (pos == 0)
        return data.size();

    const auto lead   = static_cast<unsigned char>(data[pos - 1]);
    size_t     needed = 0;
    if ((lead & 0xE0) == 0xC0)
        needed = 1;
    else if ((lead & 0xF0) == 0xE0)
        needed = 2;
    else if ((lead & 0xF8) == 0xF0)
        needed = 3;
    return trailing < needed ? pos - 1 : data.size();
}

std::wstring ConvertToWstring(const std::string_view& str, CTextFile::UnicodeType encoding, UINT codePage)
{
    std::wstring strW;
    switch (encoding)
    {
        case CTextFile::Ansi:
            strW = DecodeMultibyteData(str.data(), str.size(), codePage, false);
            break;
        case CTextFile::UTF8:
            strW = UTF8ToWide(str, false);
            break;
        default:
        {
            strW = std::wstring(reinterpret_cast<const wchar_t*>(str.data()), str.length() / 2);
            if (encoding == CTextFile::Unicode_Be)
                strW = utf16Swap(strW);
        }
        break;
    }
    return strW;
}
} // namespace

template <typename CharT = char>
std::basic_string<CharT> ConvertToString(const std::wstring& /*str*/, CTextFile::UnicodeType /*encoding*/, UINT codePage /*CP_ACP*/, CharT* /*dummy*/ = nullptr)
{
    return {};
};

template <>
std::basic_string<char> ConvertToString<char>(const std::wstring& str, CTextFile::UnicodeType encoding, UINT codePage /*CP_ACP*/, char*)
{
    switch (encoding)
    {
        case CTextFile::Unicode_Le:
        case CTextFile::Unicode_Be:
        {
            std::string strLe;
            bool        lastWasBackslash = false;
            for (const auto& ch : str)
            {
                if (lastWasBackslash)
                    strLe += CUnicodeUtils::StdGetUTF8(std::wstring(1, ch));
                else
                {
                    if (ch == '\\')
                        strLe += '\\';
                    else if (encoding == CTextFile::Unicode_Be)
                    {
                        strLe += static_cast<char>(ch & 0xFF);
                        strLe += static_cast<char>((ch >> 8) & 0xFF);
                    }
                    else
                    {
                        strLe += static_cast<char>((ch >> 8) & 0xFF);
                        strLe += static_cast<char>(ch & 0xFF);
                    }
                }
                lastWasBackslash = (ch == '\\');
            }
            return strLe;
        }
        case CTextFile::Ansi:
            return CUnicodeUtils::StdGetANSI(str, true, codePage);
        case CTextFile::UTF8:
            return CUnicodeUtils::StdGetUTF8(str);
        default:
            return "";
    }
};

template <>
std::basic_string<wchar_t> ConvertToString<wchar_t>(const std::wstring& str, CTextFile::UnicodeType encoding, UINT /*CP_ACP*/, wchar_t*)
{
    if (encoding == CTextFile::Unicode_Be)
        return utf16Swap(str);
    return str;
};

int CSearchDlg::SearchDecodedData(CSearchInfo& sInfo, const char* data, size_t size, const std::wstring& searchExpression, UINT syntaxFlags, UINT matchFlags, bool misaligned, bool utf16)
{
    const bool   stripBom = !m_bForceBinary;
    std::wstring text;
    if (utf16)
        text = DecodeUtf16Data(data, size, sInfo.encoding == CTextFile::Unicode_Be, misaligned, stripBom);
    else
        text = DecodeMultibyteData(data, size, sInfo.encoding == CTextFile::UTF8 ? CP_UTF8 : sInfo.codePage, stripBom);
    if (text.empty())
        return 0;

    std::wstring expr = searchExpression;
    if (!m_bUseRegex && m_bWholeWords)
    {
        expr = L"\\b" + expr + L"\\b";
    }

    boost::match_results<std::wstring::const_iterator> whatC;
    boost::wregex                                      wRegEx  = boost::wregex(expr, syntaxFlags);
    boost::match_flag_type                             mFlags  = static_cast<boost::match_flag_type>(matchFlags);
    std::wstring::const_iterator                       start   = text.cbegin();
    std::wstring::const_iterator                       end     = text.cend();
    std::wstring::const_iterator                       startIt = start;

    int                                                nFound  = 0;
    std::vector<long>                                  matchPositions;
    std::vector<long>                                  matchLengths;
    std::vector<std::wstring>                          captures;
    while (!m_cancelled && startIt < end)
    {
        if (!boost::regex_search(startIt, end, whatC, wRegEx, mFlags, start))
            break;

        ++nFound;
        if (m_bNotSearch)
            break;

        matchPositions.push_back(static_cast<long>(whatC[0].first - start));
        matchLengths.push_back(static_cast<long>(whatC[0].length()));
        if (m_bCaptureSearch)
            captures.push_back(whatC.format(m_replaceString, mFlags));

        startIt = whatC[0].second;
        if (startIt == whatC[0].first && startIt < end)
            ++startIt;

        mFlags |= boost::match_prev_avail;
        mFlags |= boost::match_not_bob;
    }

    if (nFound == 0 || m_bNotSearch)
        return nFound;

    TextOffset<wchar_t> textOffset;
    textOffset.CalculateLines(text.c_str(), text.c_str() + text.size(), m_cancelled);
    for (size_t i = 0; i < matchPositions.size(); ++i)
    {
        const long posMatchHead = matchPositions[i];
        long       posMatchTail = posMatchHead + matchLengths[i];
        if (matchLengths[i] > 0)
            --posMatchTail;
        const long lineStart = textOffset.LineFromPosition(posMatchHead);
        const long lineEnd   = textOffset.LineFromPosition(posMatchTail);
        long       colMatch  = textOffset.ColumnFromPosition(posMatchHead, lineStart);
        long       lenMatch  = matchLengths[i];

        if (m_bCaptureSearch)
        {
            // as in SearchOnTextFile(): one capture result per line
            const auto& capture = sInfo.matchLinesMap.try_emplace(lineStart, captures[i]).first->second;
            sInfo.matchLinesNumbers.push_back(static_cast<DWORD>(lineStart));
            sInfo.matchColumnsNumbers.push_back(static_cast<DWORD>(colMatch));
            sInfo.matchLengths.push_back(static_cast<DWORD>(capture.length()));
            ++sInfo.matchCount;
            continue;
        }

        for (long line = lineStart; line <= lineEnd; ++line)
        {
            if (!sInfo.matchLinesMap.contains(line))
            {
                auto linePos      = textOffset.PositionsFromLine(line);
                auto lineStartPos = std::get<0>(linePos);
                auto lineEndPos   = std::get<1>(linePos);
                if (lineEndPos > lineStartPos)
                    ++lineEndPos;
                const bool validLine  = lineStartPos != static_cast<size_t>(-1) && lineEndPos != static_cast<size_t>(-1) && lineStartPos < text.size() && lineEndPos >= lineStartPos;
                const auto clampedEnd = validLine ? (std::min)(lineEndPos, text.size()) : 0;
                const auto lineLength = validLine ? clampedEnd - lineStartPos : 0;
                if (validLine && lineLength > 0 && (lineLength < 4096 || m_searchSizeLimit > 0))
                    sInfo.matchLinesMap[line] = text.substr(lineStartPos, lineLength);
                else
                    sInfo.matchLinesMap[line] = L"";
            }

            const auto& sLine        = sInfo.matchLinesMap.at(line);
            long        lenLineMatch = 0;
            if (colMatch > 0 && static_cast<size_t>(colMatch - 1) < sLine.length())
            {
                lenLineMatch = static_cast<long>(sLine.length()) - colMatch + 1;
                if (lenMatch < lenLineMatch)
                    lenLineMatch = lenMatch;
            }

            sInfo.matchLinesNumbers.push_back(static_cast<DWORD>(line));
            sInfo.matchColumnsNumbers.push_back(static_cast<DWORD>(colMatch));
            sInfo.matchLengths.push_back(static_cast<DWORD>(lenLineMatch));
            if (lenMatch > lenLineMatch)
            {
                colMatch = 1;
                lenMatch -= lenLineMatch;
            }
        }
        ++sInfo.matchCount;
    }
    return nFound;
}

template <typename CharT>
int CSearchDlg::SearchByFilePath(CSearchInfo& sInfo, const std::wstring& searchRoot, const std::wstring& searchExpression, const std::wstring& replaceExpression, UINT syntaxFlags, UINT matchFlags, bool misaligned, CharT*)
{
    boost::iostreams::mapped_file_source inFile(boost::filesystem::path(sInfo.filePath));
    if (!inFile.is_open())
        return -1;

    const char* inData = inFile.data();
    size_t      inSize = inFile.size();
    if (!m_bReplace && !m_bCaptureSearch && inSize <= SEARCHBLOCKSIZE)
    {
        const int nCount = SearchDecodedData(sInfo, inData, inSize, searchExpression, syntaxFlags, matchFlags, misaligned, sizeof(CharT) > 1);
        inFile.close();
        return nCount;
    }

    size_t            skipSize = 0;
    size_t            workSize = inSize;
    size_t            dropSize = 0;
    const CharT*      fBeg     = reinterpret_cast<const CharT*>(inData);
    const CharT*      start    = fBeg;
    const CharT*      end      = fBeg + inSize / sizeof(CharT);

    TextOffset<CharT> textOffset;
    // Don't search BOM in text mode.
    if (!m_bForceBinary && ((sInfo.encoding == CTextFile::UTF8) || (sInfo.encoding == CTextFile::Unicode_Le) || (sInfo.encoding == CTextFile::Unicode_Be)))
    {
        start = textOffset.SkipBOM(fBeg, end);
    }

    skipSize = reinterpret_cast<const char*>(start) - inData;
    workSize = inSize - skipSize;
    if (sizeof(CharT) > 1)
    {
        if (misaligned && skipSize < inSize)
        {
            ++skipSize;
            --workSize;
            const char* p = reinterpret_cast<const char*>(start);
            ++p;
            start = reinterpret_cast<const CharT*>(p);
        }
        dropSize = workSize % sizeof(CharT);
        if (dropSize > 0)
            workSize -= dropSize;
    }
    if (workSize == 0)
    {
        inFile.close();
        return 0;
    }
    end                           = reinterpret_cast<const CharT*>(inData + skipSize + workSize);

    std::basic_string<CharT> expr = ConvertToString<CharT>(searchExpression, sInfo.encoding, sInfo.codePage);

    if (!m_bUseRegex && m_bWholeWords)
    {
        const CharT boundary[] = {'\\', 'b', 0};
        expr                   = boundary + expr + boundary;
    }

    boost::match_results<const CharT*>         whatC;
    boost::basic_regex<CharT>                  regEx        = boost::basic_regex<CharT>(expr, syntaxFlags);
    boost::match_flag_type                     mFlags       = static_cast<boost::match_flag_type>(matchFlags);

    size_t                                     count        = workSize / sizeof(CharT);
    size_t                                     remainder    = count % (SEARCHBLOCKSIZE / sizeof(CharT));
    const CharT*                               startIter    = start;
    const CharT*                               blockEnd     = start + remainder;

    int                                        nFound       = 0;
    std::wstring                               filePathTemp = sInfo.filePath + L".grepwinreplaced";
    std::basic_filebuf<char>                   outFileBufA;
    std::basic_string<CharT>                   repl = ConvertToString<CharT>(replaceExpression, sInfo.encoding, sInfo.codePage);
    RegexReplaceFormatter<CharT, const CharT*> replaceFmt(repl);
    if (m_bReplace) // synchronize Replace and Search for cancellation and reducing repetitive work on huge files
    {
        {
            std::lock_guard<std::mutex> lock(m_backupAndTempFilesMutex);
            m_backupAndTempFiles.insert(filePathTemp);
        }

        outFileBufA.open(filePathTemp, std::ios::out | std::ios::trunc | std::ios::binary); // overwrite
        if (!outFileBufA.is_open())
        {
            inFile.close();
            return -1;
        }
        outFileBufA.sputn(inData, skipSize);

        if constexpr (sizeof(CharT) > 1)
        {
            replaceFmt.SetReplacePair(L"${filepath}", sInfo.filePath);
            std::wstring fileNameFullW = sInfo.filePath.substr(sInfo.filePath.find_last_of('\\') + 1);
            auto         dotPosW       = fileNameFullW.find_last_of('.');
            if (dotPosW != std::string::npos)
            {
                std::wstring filename = fileNameFullW.substr(0, dotPosW);
                replaceFmt.SetReplacePair(L"${filename}", filename);
                if (fileNameFullW.size() > dotPosW)
                {
                    std::wstring fileExt = fileNameFullW.substr(dotPosW + 1);
                    replaceFmt.SetReplacePair(L"${fileext}", fileExt);
                }
            }
        }
        else
        {
            std::basic_string<CharT> filePathA = ConvertToString<CharT>(sInfo.filePath, sInfo.encoding, sInfo.codePage);
            replaceFmt.SetReplacePair("${filepath}", filePathA);
            std::string fileNameFullA = filePathA.substr(filePathA.find_last_of('\\') + 1);
            auto        dotPosA       = fileNameFullA.find_last_of('.');
            if (dotPosA != std::string::npos)
            {
                std::string filename = fileNameFullA.substr(0, dotPosA);
                replaceFmt.SetReplacePair("${filename}", filename);
                if (fileNameFullA.size() > dotPosA)
                {
                    std::string fileExt = fileNameFullA.substr(dotPosA + 1);
                    replaceFmt.SetReplacePair("${fileext}", fileExt);
                }
            }
        }
    }

    do
    {
        while (!m_cancelled && (startIter < blockEnd))
        {
            if (boost::regex_search(startIter, blockEnd, whatC, regEx, mFlags, start))
            {
                nFound++;
                if (m_bNotSearch)
                    break;
                if (m_bReplace)
                {
                    // Regex is more resource-intensive.
                    outFileBufA.sputn(reinterpret_cast<const char*>(startIter), (whatC[0].first - startIter) * sizeof(CharT));
                    if constexpr (sizeof(CharT) > 1)
                    {
                        std::wstring replaced;
                        auto         replacedIter = std::back_inserter(replaced);
                        whatC.format(replacedIter, std::ref(replaceFmt), mFlags);
                        outFileBufA.sputn(reinterpret_cast<const char*>(replaced.c_str()), replaced.length() * 2);
                    }
                    else
                    {
                        std::ostreambuf_iterator<char> outIter(&outFileBufA);
                        whatC.format(outIter, std::ref(replaceFmt), mFlags);
                    }
                }
                startIter = whatC[0].second;
                if (startIter == whatC[0].first) // ^$
                {
                    if (startIter < blockEnd)
                    {
                        if (m_bReplace)
                            outFileBufA.sputn(reinterpret_cast<const char*>(startIter), sizeof(CharT)); // the next match starts behind this char
                        ++startIter;
                    }
                }
            }
            else
            {
                // no found in this block
                if (m_bReplace)
                    outFileBufA.sputn(reinterpret_cast<const char*>(startIter), (blockEnd - startIter) * sizeof(CharT));
                startIter = blockEnd;
                break;
            }
            //
            mFlags |= boost::match_prev_avail;
            mFlags |= boost::match_not_bob;
            // Position: text mode skips BOM; binary mode includes BOM.
            sInfo.matchLinesNumbers.push_back(static_cast<DWORD>(whatC[0].first - start));
            sInfo.matchColumnsNumbers.push_back(static_cast<DWORD>(whatC[0].length()));
            ++sInfo.matchCount;
        }
        if (m_bNotSearch && nFound > 0)
            break;
        if (blockEnd < end)
            blockEnd += SEARCHBLOCKSIZE / sizeof(CharT);
        else
            break;
    } while (!m_cancelled);

    bool bAdopt = false;
    if (m_bReplace)
    {
        if (nFound > 0)
        {
            bAdopt = true;
            if (dropSize > 0 && !m_cancelled)
            {
                outFileBufA.sputc(inData[inSize - 1]);
            }
        }
        outFileBufA.close(); // reduce memory ASAP for huge files
        if (!bAdopt)
        {
            // if cancelled or failed but found any, keep `filePathTemp` to give some hints
            DeleteFile(filePathTemp.c_str());
        }
    }
    if (nFound > 0)
    {
        if ((sInfo.encoding != CTextFile::Binary) && !m_bNotSearch)
        {
            // Position: text mode skips BOM; binary mode includes BOM.
            if (blockEnd - start < 4 * SEARCHBLOCKSIZE)
                textOffset.CalculateLines(start, blockEnd, false);
            else
                textOffset.CalculateLines(start, blockEnd, m_cancelled);
            for (size_t mp = 0; mp < sInfo.matchLinesNumbers.size(); ++mp)
            {
                // return the nearest position to give some hints when cancelled
                auto pos                      = sInfo.matchLinesNumbers[mp];
                sInfo.matchLinesNumbers[mp]   = textOffset.LineFromPosition(pos);
                auto lenMatchLength           = sInfo.matchColumnsNumbers[mp];
                sInfo.matchColumnsNumbers[mp] = textOffset.ColumnFromPosition(pos, sInfo.matchLinesNumbers[mp]);
                auto linePos                  = textOffset.PositionsFromLine(sInfo.matchLinesNumbers[mp]);
                auto lineStart                = std::get<0>(linePos);
                auto lineEnd                  = std::get<1>(linePos); // the next start
                if (lineEnd > lineStart)                              // exclude EOF
                    lineEnd++;
                auto lineLength = lineEnd - lineStart;
                pos             = sInfo.matchLinesNumbers[mp];
                if (lineLength > 0 && lineLength < 4096) // ignore lines longer than 4kb
                {
                    if constexpr (std::is_same_v<CharT, wchar_t>)
                    {
                        if (!sInfo.matchLinesMap.contains(pos))
                        {
                            auto sLine = std::basic_string<CharT>(static_cast<const CharT*>(start + lineStart), lineLength);
                            if (sInfo.encoding == CTextFile::Unicode_Be)
                                sLine = utf16Swap(sLine);
                            sInfo.matchLinesMap[pos] = sLine;
                        }
                        const auto& sLine = sInfo.matchLinesMap[pos];
                        lenMatchLength    = min(lenMatchLength, static_cast<DWORD>(sLine.length() - sInfo.matchColumnsNumbers[mp]));
                        sInfo.matchLengths.push_back(lenMatchLength);
                    }
                    else
                    {
                        auto sLineA    = std::basic_string_view<CharT>(static_cast<const CharT*>(start + lineStart), lineLength);
                        lenMatchLength = min(lenMatchLength, static_cast<DWORD>(sLineA.length() - sInfo.matchColumnsNumbers[mp]));
                        if (!sInfo.matchLinesMap.contains(pos))
                        {
                            auto sLine               = ConvertToWstring(sLineA, sInfo.encoding, sInfo.codePage);
                            sInfo.matchLinesMap[pos] = sLine;
                        }
                        sInfo.matchLengths.push_back(lenMatchLength);
                    }
                }
                else
                {
                    sInfo.matchLinesMap[pos] = L"";
                    sInfo.matchLengths.push_back(0);
                }
            }
        }
    }

    inFile.close();
    if (bAdopt && !m_cancelled)
    {
        AdoptTempResultFile(sInfo, searchRoot, filePathTemp);
    }

    return nFound;
}

void CSearchDlg::SendResult(const CSearchInfo& sInfo, const int nCount)
{
    // Classify the one with error as skipped, and show the error.
    SendMessage(*this, SEARCH_PROGRESS, (nCount >= 0), 0);
    bool bAsResult = m_bNotSearch ? (nCount <= 0) : (nCount != 0);
    if (bAsResult)
        SendMessage(*this, SEARCH_FOUND, bAsResult, reinterpret_cast<LPARAM>(&sInfo));
}

int CSearchDlg::SearchFileStart(CSearchInfo& sInfo, const std::wstring& searchExpression, UINT syntaxFlags, UINT matchFlags)
{
    std::string data;
    if (!ReadFileStart(sInfo.filePath, m_searchSizeLimit, data))
    {
        sInfo.readError = true;
        return -1;
    }

    CTextFile::UnicodeType type = CTextFile::Binary;
    if (!m_bForceBinary)
    {
        CTextFileStart textFile;
        const auto     nNullCount = GetNullbyteCountForBinary(static_cast<__int64>(data.size()));
        if (nNullCount > 0)
            textFile.SetNullbyteCountForBinary(nNullCount);
        type = textFile.GetTypeOf(data, sInfo.fileSize);
        if (m_bUTF8 && type != CTextFile::Binary)
            type = CTextFile::UTF8;
    }
    sInfo.encoding = type;
    if (type == CTextFile::Binary && !m_bIncludeBinary && !m_bForceBinary)
        return -1;

    std::vector<CTextFile::UnicodeType> encodingTries;
    switch (type)
    {
        case CTextFile::Binary:
            encodingTries = {CTextFile::UTF8, CTextFile::Ansi, CTextFile::Unicode_Le, CTextFile::Unicode_Be};
            break;
        case CTextFile::Unicode_Le:
        {
            encodingTries     = {type};
            bool hasBOM       = false;
            bool inconclusive = false;
            int  skip         = 0;
            if (GetCodepageFromBuf(data.data(), static_cast<int>(data.size()), hasBOM, inconclusive, skip) == 1201)
                encodingTries.push_back(CTextFile::Unicode_Be);
        }
        break;
        default:
            encodingTries = {type};
            break;
    }

    // the data ends where the limit is, not where the line, the word or the file ends
    matchFlags |= boost::match_not_eol | boost::match_not_eow | boost::match_not_eob;

    int nCount = -1;
    for (auto assumption : encodingTries)
    {
        const bool isUtf16 = assumption == CTextFile::Unicode_Le || assumption == CTextFile::Unicode_Be;
        size_t     size    = data.size();
        if (assumption == CTextFile::UTF8)
            size = SizeWithoutIncompleteUtf8(data);
        sInfo.encoding = assumption;
        try
        {
            nCount = SearchDecodedData(sInfo, data.data(), size, searchExpression, syntaxFlags, matchFlags, false, isUtf16);
            if (isUtf16 && type == CTextFile::Binary)
                nCount += SearchDecodedData(sInfo, data.data(), size, searchExpression, syntaxFlags, matchFlags, true, isUtf16);
            sInfo.exception.clear();
        }
        catch (const std::exception& ex)
        {
            sInfo.exception = CUnicodeUtils::StdGetUnicode(ex.what());
        }
        if (nCount > 0 || m_cancelled)
            break;
    }
    if (nCount <= 0)
        sInfo.encoding = type;
    return nCount;
}

void CSearchDlg::SearchFile(CSearchInfo sInfo, const std::wstring& searchRoot)
{
    CTextFile              textFile;
    CTextFile::UnicodeType type        = CTextFile::AutoType;
    bool                   bLoadResult = false;
    const bool             bStartOnly  = m_searchSizeLimit > 0 && sInfo.fileSize > static_cast<__int64>(m_searchSizeLimit);
    if (bStartOnly || m_bForceBinary)
    {
        type = CTextFile::Binary;
    }
    else
    {
        ProfileTimer profile((L"file load and parse: " + sInfo.filePath).c_str());
        const auto   nNullCount = GetNullbyteCountForBinary(sInfo.fileSize);
        if (nNullCount > 0)
            textFile.SetNullbyteCountForBinary(nNullCount);
        textFile.SetCodePageCallback([this](const BYTE* buf, DWORD bufSize, bool isBinary) -> UINT {
            std::string textPieces;
            if (isBinary)
            {
                if (!m_bIncludeBinary)
                    return CP_ACP; // the file won't be searched
                textPieces = ExtractTextPieces(buf, bufSize);
                if (textPieces.empty())
                    return CP_ACP;
                buf     = reinterpret_cast<const BYTE*>(textPieces.data());
                bufSize = static_cast<DWORD>(textPieces.size());
            }

            int  bytesConsumed = 0;
            bool isReliable    = false;
            UINT encoding      = CP_ACP;
            auto enc           = CompactEncDet::DetectEncoding(reinterpret_cast<const char*>(buf),
                                                               bufSize,
                                                               nullptr, nullptr, nullptr,
                                                               Encoding::UNKNOWN_ENCODING,
                                                               Language::UNKNOWN_LANGUAGE,
                                                               CompactEncDet::QUERY_CORPUS,
                                                               true,
                                                               &bytesConsumed,
                                                               &isReliable);
            if (isReliable)
            {
                Microsoft::WRL::ComPtr<IMultiLanguage> ml;
                if (SUCCEEDED(CoCreateInstance(CLSID_CMultiLanguage, nullptr,
                                               CLSCTX_ALL,
                                               IID_IMultiLanguage, (void**)&ml)))
                {
                    auto         charset = MimeEncodingName(enc);
                    MIMECSETINFO charsetInfo{};
                    _bstr_t      wCs = CUnicodeUtils::StdGetUnicode(charset).c_str();
                    if (SUCCEEDED(ml->GetCharsetInfo(wCs, &charsetInfo)))
                    {
                        encoding = charsetInfo.uiInternetEncoding;
                    }
                    else if (encodings.contains(charset))
                    {
                        encoding = encodings.at(charset);
                    }
                }
            }

            // binary files are searched byte wise: ASCII would lose all other chars
            // of the search string, and UTF-16/32/7 are no byte encodings
            if (isBinary && (encoding == 20127 || encoding == 1200 || encoding == 1201 ||
                             encoding == 12000 || encoding == 12001 || encoding == CP_UTF7))
                encoding = CP_ACP;

            return encoding;
        });
        bLoadResult = textFile.Load(sInfo.filePath.c_str(), type, m_bUTF8, m_cancelled);
    }

    sInfo.encoding = type;
    sInfo.codePage = textFile.GetCodePage();
    int nCount     = -1; // -1: skipped/failed; 0: searched, but 0 matches; > 0: got matches
    if (m_cancelled)     // big file
    {
        SendResult(sInfo, nCount);
        return;
    }

    std::wstring searchExpression  = m_searchString;
    std::wstring replaceExpression = m_replaceString;
    if (m_bUseRegex)
    {
        replaceGrepWinFilePathVariables(searchExpression, sInfo.filePath);
        if (m_bReplace)
        {
            replaceGrepWinFilePathVariables(replaceExpression, sInfo.filePath);
        }
    }

    UINT syntaxFlags = boost::regex::normal;
    if (!m_bCaseSensitive)
        syntaxFlags |= boost::regbase::icase;
    boost::match_flag_type matchFlags = boost::match_default | boost::format_all;
    if (!m_bDotMatchesNewline)
        matchFlags |= boost::match_not_dot_newline;

    // bLoadResult = false;    // test SearchByFilePath()
    if (bStartOnly)
    {
        nCount = SearchFileStart(sInfo, searchExpression, syntaxFlags, matchFlags);
    }
    else if (type == CTextFile::AutoType) // reading the file failed
    {
        sInfo.readError = true;
    }
    else if (bLoadResult && type != CTextFile::Binary) // transcoded
    {
        try
        {
            nCount = SearchOnTextFile(sInfo, searchRoot, searchExpression, replaceExpression, syntaxFlags, matchFlags, textFile);
        }
        catch (const std::exception& ex)
        {
            sInfo.exception = CUnicodeUtils::StdGetUnicode(ex.what());
        }

        if (nCount <= 0 && type == CTextFile::Unicode_Le && !textFile.HasBOM() && sInfo.exception.empty() &&
            !m_bReplace && !m_bCaptureSearch && textFile.GetFileLength() > 0 && textFile.GetFileLength() <= SEARCHBLOCKSIZE)
        {
            bool hasBOM       = false;
            bool inconclusive = false;
            int  skip         = 0;
            if (GetCodepageFromBuf(textFile.GetFileContent(), textFile.GetFileLength(), hasBOM, inconclusive, skip) == 1201)
            {
                sInfo.encoding = CTextFile::Unicode_Be;
                try
                {
                    nCount = SearchDecodedData(sInfo, static_cast<const char*>(textFile.GetFileContent()), static_cast<size_t>(textFile.GetFileLength()), searchExpression, syntaxFlags, matchFlags, false, true);
                }
                catch (const std::exception& ex)
                {
                    sInfo.exception = CUnicodeUtils::StdGetUnicode(ex.what());
                }
                if (nCount <= 0)
                    sInfo.encoding = type;
            }
        }
    }
    else if ((type != CTextFile::Binary) || m_bIncludeBinary || m_bForceBinary)
    {
        // file is either too big or binary.
        // types: Ansi, UTF8, Unicode_Le, Unicode_Be and Binary
        std::vector<CTextFile::UnicodeType> encodingTries;

        {
            switch (type)
            {
                case CTextFile::Binary:
                {
                    // Treating a multibyte char as a byte squences:
                    //  yields part of it may be matched as a standalone char,
                    //  incorrectly decoded, line and column result mismatch is expected.
                    // Windows prefers UTF8 now.
                    encodingTries = {CTextFile::UTF8, CTextFile::Ansi};
                }
                break;
                case CTextFile::UTF8:
                case CTextFile::Ansi:
                    encodingTries = {type};
                    break;
                default:
                    break;
            }
            for (auto assumption : encodingTries)
            {
                sInfo.encoding = assumption;
                try
                {
                    nCount          = SearchByFilePath<char>(sInfo, searchRoot, searchExpression, replaceExpression, syntaxFlags, matchFlags, false);
                    sInfo.exception = L"";
                }
                catch (const std::exception& ex)
                {
                    sInfo.exception = CUnicodeUtils::StdGetUnicode(ex.what());
                }
                if (nCount > 0)
                {
                    break; // try all is consuming
                }
            }
        }

        // For unicode, open the file in wide char mode to get meaningful line, column and match length.
        if (nCount <= 0 && (type == CTextFile::Unicode_Le || type == CTextFile::Unicode_Be || type == CTextFile::Binary))
        {
            switch (type)
            {
                case CTextFile::Binary:
                    encodingTries = {CTextFile::Unicode_Le, CTextFile::Unicode_Be};
                    break;
                case CTextFile::Unicode_Le:
                case CTextFile::Unicode_Be:
                default:
                    encodingTries = {type};
                    break;
            }
            for (auto assumption : encodingTries)
            {
                sInfo.encoding = assumption;
                try
                {
                    nCount += SearchByFilePath<wchar_t>(sInfo, searchRoot, searchExpression, replaceExpression, syntaxFlags, matchFlags, false);
                    if (type == CTextFile::Binary)
                        nCount += SearchByFilePath<wchar_t>(sInfo, searchRoot, searchExpression, replaceExpression, syntaxFlags, matchFlags, true);
                    sInfo.exception = L"";
                }
                catch (const std::exception& ex)
                {
                    sInfo.exception = CUnicodeUtils::StdGetUnicode(ex.what());
                }
                if (nCount > 0)
                {
                    break; // try all is consuming
                }
            }
        }
        // sInfo.encoding = type; // show the matched encoding
    }

    sInfo.searchPattern = m_searchString;
    SendResult(sInfo, nCount);
}

DWORD WINAPI SearchThreadEntry(LPVOID lpParam)
{
    CSearchDlg* pThis = static_cast<CSearchDlg*>(lpParam);
    if (pThis)
        return pThis->SearchThread();
    return 0L;
}

void CSearchDlg::formatDate(wchar_t dateNative[], const FILETIME& fileTime, bool forceShortFmt)
{
    dateNative[0] = '\0';

    // Convert UTC to local time
    SYSTEMTIME systemTime;
    FileTimeToSystemTime(&fileTime, &systemTime);

    static TIME_ZONE_INFORMATION timeZone = {-1};
    if (timeZone.Bias == -1)
        GetTimeZoneInformation(&timeZone);

    SYSTEMTIME localSystime;
    SystemTimeToTzSpecificLocalTime(&timeZone, &systemTime, &localSystime);

    wchar_t timeBuf[GREPWIN_DATEBUFFER] = {};
    wchar_t dateBuf[GREPWIN_DATEBUFFER] = {};

    LCID    locale                      = MAKELCID(MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), SORT_DEFAULT);

    /// reusing this instance is vital for \ref formatDate performance

    DWORD   flags                       = forceShortFmt ? DATE_SHORTDATE : DATE_LONGDATE;

    GetDateFormat(locale, flags, &localSystime, nullptr, dateBuf, GREPWIN_DATEBUFFER);
    GetTimeFormat(locale, 0, &localSystime, nullptr, timeBuf, GREPWIN_DATEBUFFER);
    wcsncat_s(dateNative, GREPWIN_DATEBUFFER, dateBuf, GREPWIN_DATEBUFFER);
    wcsncat_s(dateNative, GREPWIN_DATEBUFFER, L" ", GREPWIN_DATEBUFFER);
    wcsncat_s(dateNative, GREPWIN_DATEBUFFER, timeBuf, GREPWIN_DATEBUFFER);
}

void CSearchDlg::AutoSizeAllColumns()
{
    HWND             hListControl      = GetDlgItem(*this, IDC_RESULTLIST);
    auto             headerCtrl        = ListView_GetHeader(hListControl);
    int              nItemCount        = ListView_GetItemCount(hListControl);
    wchar_t          textBuf[MAX_PATH] = {};
    std::vector<int> colWidths;
    if (headerCtrl)
    {
        int  maxCol   = Header_GetItemCount(headerCtrl) - 1;
        int  imgWidth = 0;
        auto hImgList = ListView_GetImageList(hListControl, LVSIL_SMALL);
        if (hImgList && ImageList_GetImageCount(hImgList))
        {
            IMAGEINFO imgInfo;
            ImageList_GetImageInfo(hImgList, 0, &imgInfo);
            imgWidth = (imgInfo.rcImage.right - imgInfo.rcImage.left) + CDPIAware::Instance().Scale(*this, 3); // 3 pixels between icon and text
        }
        for (int col = 0; col <= maxCol; col++)
        {
            HDITEM hdi     = {};
            hdi.mask       = HDI_TEXT;
            hdi.pszText    = textBuf;
            hdi.cchTextMax = _countof(textBuf);
            Header_GetItem(headerCtrl, col, &hdi);
            int cx  = ListView_GetStringWidth(hListControl, hdi.pszText) + 20; // 20 pixels for col separator and margin

            int inc = max(1, nItemCount / 1000);
            for (int index = 0; index < nItemCount; index = index + inc)
            {
                // get the width of the string and add 14 pixels for the column separator and margins
                ListView_GetItemText(hListControl, index, col, textBuf, _countof(textBuf));
                int lineWidth = ListView_GetStringWidth(hListControl, textBuf) + CDPIAware::Instance().Scale(*this, 14);
                // add the image size
                if (col == 0)
                    lineWidth += imgWidth;
                if (cx < lineWidth)
                    cx = lineWidth;
            }
            colWidths.push_back(cx);
        }
    }
    bool fileList = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
    if (!fileList)
    {
        RECT rc{};
        ListView_GetItemRect(hListControl, 0, &rc, LVIR_BOUNDS);
        int  cxVScroll = GetSystemMetrics(SM_CXVSCROLL);
        auto itemWidth = rc.right - rc.left - cxVScroll;
        if (nItemCount > 0)
        {
            GetClientRect(hListControl, &rc);
            if (itemWidth < rc.right - rc.left)
            {
                itemWidth = rc.right - rc.left;
            }
        }
        auto totalWidth = std::accumulate(colWidths.begin(), colWidths.end(), 0);
        totalWidth -= colWidths[colWidths.size() - 2];
        auto textWidth = itemWidth - totalWidth;
        if (textWidth > 0)
            colWidths[colWidths.size() - 2] = textWidth;
        else
        {
            colWidths[colWidths.size() - 1] = 100;
            totalWidth                      = std::accumulate(colWidths.begin(), colWidths.end(), 0);
            totalWidth -= colWidths[colWidths.size() - 2];
            textWidth = itemWidth - totalWidth;
            if (textWidth > 0)
                colWidths[colWidths.size() - 2] = textWidth;
        }
    }
    int col = 0;
    for (const auto& colWidth : colWidths)
    {
        ListView_SetColumnWidth(hListControl, col, colWidth);
        ++col;
    }
}

int CSearchDlg::GetSelectedListIndex(int index)
{
    bool fileList = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
    return GetSelectedListIndex(fileList, index);
}

int CSearchDlg::GetSelectedListIndex(bool fileList, int index) const
{
    if (fileList)
        return index;
    auto [itemsIndex, itemsSubIndex] = m_listItems[index];
    return itemsIndex;
}

bool CSearchDlg::FailedShowMessage(HRESULT hr)
{
    if (FAILED(hr))
    {
        _com_error err(hr);
        MessageBox(nullptr, L"grepWin", err.ErrorMessage(), MB_ICONERROR);
        return true;
    }
    return false;
}

void CSearchDlg::CheckForUpdates(bool force)
{
    bool bNewerAvailable = false;
    // check for newer versions
    bool doCheck         = true;
    if (bPortable)
        doCheck = !!_wtoi(g_iniFile.GetValue(L"global", L"CheckForUpdates", L"1"));
    else
        doCheck = !!static_cast<DWORD>(CRegStdDWORD(L"Software\\grepWin\\CheckForUpdates", 1));
    if (doCheck)
    {
        time_t now;
        time(&now);
        time_t last = 0;
        if (bPortable)
        {
            last = _wtoll(g_iniFile.GetValue(L"global", L"CheckForUpdatesLast", L"0"));
        }
        else
        {
            last = _wtoll(static_cast<std::wstring>(CRegStdString(L"Software\\grepWin\\CheckForUpdatesLast", L"0")).c_str());
        }
        double days = std::difftime(now, last) / (60LL * 60LL * 24LL);
        if ((days >= 7.0) || force)
        {
            std::wstring tempFile  = CTempFiles::Instance().GetTempFilePath(true);

            std::wstring sCheckURL = L"https://raw.githubusercontent.com/stefankueng/grepWin/main/version.txt";
            HRESULT      res       = URLDownloadToFile(nullptr, sCheckURL.c_str(), tempFile.c_str(), 0, nullptr);
            if (res == S_OK)
            {
                if (bPortable)
                {
                    g_iniFile.SetValue(L"global", L"CheckForUpdatesLast", std::to_wstring(now).c_str());
                }
                else
                {
                    // ReSharper disable once CppEntityAssignedButNoRead
                    auto regLast = CRegStdString(L"Software\\grepWin\\CheckForUpdatesLast", L"0");
                    regLast      = std::to_wstring(now);
                }
                std::ifstream file;
                file.open(tempFile.c_str());
                if (file.good())
                {
                    char line[1024];
                    file.getline(line, sizeof(line));
                    auto verLine    = CUnicodeUtils::StdGetUnicode(line);
                    bNewerAvailable = IsVersionNewer(verLine);
                    file.getline(line, sizeof(line));
                    auto updateUrl = CUnicodeUtils::StdGetUnicode(line);
                    if (bNewerAvailable)
                    {
                        if (bPortable)
                        {
                            g_iniFile.SetValue(L"global", L"CheckForUpdatesVersion", verLine.c_str());
                            g_iniFile.SetValue(L"global", L"CheckForUpdatesUrl", updateUrl.c_str());
                        }
                        else
                        {
                            // ReSharper disable once CppEntityAssignedButNoRead
                            auto regVersion   = CRegStdString(L"Software\\grepWin\\CheckForUpdatesVersion", L"");
                            regVersion        = verLine;
                            // ReSharper disable once CppEntityAssignedButNoRead
                            auto regUpdateUrl = CRegStdString(L"Software\\grepWin\\CheckForUpdatesUrl", L"");
                            regUpdateUrl      = updateUrl;
                        }
                        ShowUpdateAvailable();
                    }
                }
                file.close();
                DeleteFile(tempFile.c_str());
            }
        }
    }
}

void CSearchDlg::ShowUpdateAvailable()
{
    std::wstring sVersion;
    std::wstring updateUrl;
    if (bPortable)
    {
        sVersion  = g_iniFile.GetValue(L"global", L"CheckForUpdatesVersion", L"");
        updateUrl = g_iniFile.GetValue(L"global", L"CheckForUpdatesUrl", L"");
    }
    else
    {
        sVersion  = CRegStdString(L"Software\\grepWin\\CheckForUpdatesVersion", L"");
        updateUrl = CRegStdString(L"Software\\grepWin\\CheckForUpdatesUrl", L"");
    }
    if (IsVersionNewer(sVersion))
    {
        auto sUpdateAvailable = TranslatedString(hResource, IDS_UPDATEAVAILABLE);
        sUpdateAvailable      = CStringUtils::Format(sUpdateAvailable.c_str(), sVersion.c_str());
        auto sLinkText        = CStringUtils::Format(L"<a href=\"%s\">%s</a>", updateUrl.c_str(), sUpdateAvailable.c_str());
        SetDlgItemText(*this, IDC_UPDATELINK, sLinkText.c_str());
        ShowWindow(GetDlgItem(*this, IDC_UPDATELINK), SW_SHOW);
    }
}

bool CSearchDlg::IsVersionNewer(const std::wstring& sVer)
{
    int            major = 0;
    int            minor = 0;
    int            micro = 0;
    int            build = 0;

    const wchar_t* pLine = sVer.c_str();

    major                = _wtoi(pLine);
    pLine                = wcschr(pLine, '.');
    if (pLine)
    {
        pLine++;
        minor = _wtoi(pLine);
        pLine = wcschr(pLine, '.');
        if (pLine)
        {
            pLine++;
            micro = _wtoi(pLine);
            pLine = wcschr(pLine, '.');
            if (pLine)
            {
                pLine++;
                build = _wtoi(pLine);
            }
        }
    }
    bool isNewer = false;
    if (major > GREPWIN_VERMAJOR)
        isNewer = true;
    else if ((minor > GREPWIN_VERMINOR) && (major == GREPWIN_VERMAJOR))
        isNewer = true;
    else if ((micro > GREPWIN_VERMICRO) && (minor == GREPWIN_VERMINOR) && (major == GREPWIN_VERMAJOR))
        isNewer = true;
    else if ((build > GREPWIN_VERBUILD) && (micro == GREPWIN_VERMICRO) && (minor == GREPWIN_VERMINOR) && (major == GREPWIN_VERMAJOR))
        isNewer = true;
    return isNewer;
}

bool CSearchDlg::CloneWindow()
{
    if (!SaveSettings())
        return false;
    if (bPortable)
    {
        FILE* pFile = nullptr;
        _wfopen_s(&pFile, g_iniPath.c_str(), L"wb");
        g_iniFile.SaveFile(pFile);
        fclose(pFile);
    }

    std::wstring arguments;
    arguments += CStringUtils::Format(L" /searchpath:\"%s\"", m_searchPath.c_str());
    arguments += CStringUtils::Format(L" /searchfor:\"%s\"", m_searchString.c_str());
    arguments += CStringUtils::Format(L" /replacewith:\"%s\"", m_replaceString.c_str());
    arguments += L" /new";
    auto             file = CPathUtils::GetModulePath();

    SHELLEXECUTEINFO sei  = {};
    sei.cbSize            = sizeof(SHELLEXECUTEINFO);
    sei.lpVerb            = TEXT("open");
    sei.lpFile            = file.c_str();
    sei.lpParameters      = arguments.c_str();
    sei.nShow             = SW_SHOWNORMAL;
    ShellExecuteEx(&sei);
    return true;
}
void CSearchDlg::doFilter()
{
    HWND hListControl = GetDlgItem(*this, IDC_RESULTLIST);
    SendMessage(hListControl, WM_SETREDRAW, FALSE, 0);

    auto filterText = GetDlgItemText(IDC_FILTER);
    bool noFilter   = wcslen(filterText.get()) == 0;
    m_items.clear();
    for (const auto& item : m_origItems)
    {
        if (noFilter || StrStrI(item.filePath.c_str(), filterText.get()))
            m_items.push_back(&item);
        else
        {
            for (const auto& text : item.matchLinesMap | std::views::values)
            {
                if (StrStrI(text.c_str(), filterText.get()))
                {
                    m_items.push_back(&item);
                    break;
                }
            }
        }
    }
    filterItemsList(filterText.get());
    ShowWindow(GetDlgItem(*this, IDC_EXPORT), m_items.empty() ? SW_HIDE : SW_SHOW);
    bool fileList = (IsDlgButtonChecked(*this, IDC_RESULTFILES) == BST_CHECKED);
    ListView_SetItemCountEx(hListControl, fileList ? m_items.size() : m_listItems.size(), LVSICF_NOSCROLL);
    SendMessage(hListControl, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(hListControl, nullptr, nullptr, RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN);
}
void CSearchDlg::filterItemsList(const wchar_t* filterString)
{
    m_listItems.clear();
    bool noFilter = wcslen(filterString) == 0;
    int  index    = 0;
    for (const auto& item : m_items)
    {
        int subIndex = 0;
        for (const auto& lineNumber : item->matchLinesNumbers)
        {
            std::wstring text;
            if (item->matchLinesMap.contains(lineNumber))
                text = item->matchLinesMap.at(lineNumber);
            if (noFilter || StrStrI(text.c_str(), filterString))
            {
                m_listItems.push_back({index, subIndex});
            }
            ++subIndex;
        }
        ++index;
    }
    if (m_sortByLine)
        SortContentByLine();
}

void CSearchDlg::SortContentByLine(bool preserveSelection)
{
    HWND                          hListControl = GetDlgItem(*this, IDC_RESULTLIST);
    std::set<std::pair<int, int>> selected;
    std::pair<int, int>           focused{-1, -1};
    if (preserveSelection)
    {
        int row = -1;
        while ((row = ListView_GetNextItem(hListControl, row, LVNI_SELECTED)) != -1)
        {
            const auto& item = m_listItems[row];
            selected.emplace(item.itemsIndex, item.itemsSubIndex);
        }
        row = ListView_GetNextItem(hListControl, -1, LVNI_FOCUSED);
        if (row >= 0)
        {
            const auto& item = m_listItems[row];
            focused          = {item.itemsIndex, item.itemsSubIndex};
        }
    }

    std::ranges::sort(m_listItems, [this](const ListItemsItem& left, const ListItemsItem& right) {
        const auto* leftInfo    = m_items[left.itemsIndex];
        const auto* rightInfo   = m_items[right.itemsIndex];
        // Binary results have no displayed line number and always follow text results.
        bool        leftBinary  = leftInfo->encoding == CTextFile::Binary;
        bool        rightBinary = rightInfo->encoding == CTextFile::Binary;
        if (leftBinary != rightBinary)
            return !leftBinary;
        if (!leftBinary)
        {
            auto leftLine  = leftInfo->matchLinesNumbers[left.itemsSubIndex];
            auto rightLine = rightInfo->matchLinesNumbers[right.itemsSubIndex];
            if (leftLine != rightLine)
                return m_bAscending ? leftLine < rightLine : leftLine > rightLine;
        }
        auto pathCompare = leftInfo->filePath.compare(rightInfo->filePath);
        if (pathCompare != 0)
            return pathCompare < 0;
        if (!leftBinary)
        {
            auto leftColumn  = leftInfo->matchColumnsNumbers[left.itemsSubIndex];
            auto rightColumn = rightInfo->matchColumnsNumbers[right.itemsSubIndex];
            if (leftColumn != rightColumn)
                return leftColumn < rightColumn;
        }
        if (left.itemsIndex != right.itemsIndex)
            return left.itemsIndex < right.itemsIndex;
        return left.itemsSubIndex < right.itemsSubIndex;
    });

    if (preserveSelection)
    {
        bool blockUpdate = m_bBlockUpdate;
        m_bBlockUpdate   = true;
        ListView_SetItemState(hListControl, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        int row = 0;
        for (const auto& item : m_listItems)
        {
            std::pair<int, int> key{item.itemsIndex, item.itemsSubIndex};
            UINT                state = selected.contains(key) ? LVIS_SELECTED : 0;
            if (key == focused)
                state |= LVIS_FOCUSED;
            if (state)
                ListView_SetItemState(hListControl, row, state, LVIS_SELECTED | LVIS_FOCUSED);
            ++row;
        }
        m_bBlockUpdate  = blockUpdate;
        m_selectedItems = ListView_GetSelectedCount(hListControl);
        UpdateInfoLabel();
    }
}
