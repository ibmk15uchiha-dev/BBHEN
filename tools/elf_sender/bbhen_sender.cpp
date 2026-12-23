/* Copyright (C) 2026 BBHEN (BlueBerryHEN)
 *
 * Standalone Windows ELF Payload Sender for PS5 (elfldr on port 9021).
 * Double-click for GUI, or pass: BBHEN-Sender.exe <ps5_ip> <payload.elf> [port]
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr wchar_t kAppTitle[] = L"BBHEN ELF Sender";
constexpr wchar_t kWindowClass[] = L"BBHENElfSenderWnd";
constexpr wchar_t kDefaultPort[] = L"9021";

// BBHEN Blue Aesthetic & White Text palette
constexpr COLORREF kColBg = RGB(10, 26, 58);         // #0A1A3A deep blueberry navy
constexpr COLORREF kColSurface = RGB(16, 40, 88);    // #102858 input/log surface
constexpr COLORREF kColAccent = RGB(30, 107, 255);   // #1E6BFF electric cobalt
constexpr COLORREF kColAccentHover = RGB(56, 128, 255);
constexpr COLORREF kColSecondary = RGB(24, 58, 122); // #183A7A secondary button
constexpr COLORREF kColWhite = RGB(255, 255, 255);
constexpr COLORREF kColMuted = RGB(166, 212, 255);

enum ControlId : int {
  kIdIpEdit = 101,
  kIdPortEdit = 102,
  kIdFileEdit = 103,
  kIdBrowseBtn = 104,
  kIdSendBtn = 105,
  kIdProgress = 106,
  kIdLogEdit = 107,
  kIdStatusLabel = 108,
};

constexpr UINT kMsgLog = WM_APP + 1;
constexpr UINT kMsgProgress = WM_APP + 2;
constexpr UINT kMsgDone = WM_APP + 3;

HWND g_hwnd = nullptr;
HWND g_ip_edit = nullptr;
HWND g_port_edit = nullptr;
HWND g_file_edit = nullptr;
HWND g_browse_btn = nullptr;
HWND g_send_btn = nullptr;
HWND g_progress = nullptr;
HWND g_status_lbl = nullptr;
HWND g_log_edit = nullptr;

HBRUSH g_brush_bg = nullptr;
HBRUSH g_brush_surface = nullptr;
HFONT g_font_title = nullptr;
HFONT g_font_ui = nullptr;
HFONT g_font_mono = nullptr;

std::atomic<bool> g_sending{false};

std::wstring get_exe_dir() {
  wchar_t buf[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, buf, MAX_PATH);
  std::wstring p(buf);
  const size_t slash = p.find_last_of(L"\\/");
  return (slash == std::wstring::npos) ? L"." : p.substr(0, slash);
}

std::wstring get_config_path() {
  return get_exe_dir() + L"\\BBHEN-Sender.ini";
}

void save_settings(const std::wstring &ip, const std::wstring &port,
                   const std::wstring &file) {
  const std::wstring ini = get_config_path();
  WritePrivateProfileStringW(L"PS5", L"IP", ip.c_str(), ini.c_str());
  WritePrivateProfileStringW(L"PS5", L"Port", port.c_str(), ini.c_str());
  WritePrivateProfileStringW(L"PS5", L"LastFile", file.c_str(), ini.c_str());
}

std::wstring read_ini(const wchar_t *key, const wchar_t *def) {
  wchar_t buf[MAX_PATH] = {};
  GetPrivateProfileStringW(L"PS5", key, def, buf, MAX_PATH,
                           get_config_path().c_str());
  return std::wstring(buf);
}

std::wstring get_window_text(HWND h) {
  const int len = GetWindowTextLengthW(h);
  std::wstring s(static_cast<size_t>(len) + 1, L'\0');
  GetWindowTextW(h, s.data(), len + 1);
  s.resize(static_cast<size_t>(len));
  return s;
}

std::string wide_to_utf8(const std::wstring &w) {
  if (w.empty())
    return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0,
                                    nullptr, nullptr);
  std::string out(static_cast<size_t>(n > 0 ? n - 1 : 0), '\0');
  if (n > 1) {
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), n, nullptr,
                        nullptr);
  }
  return out;
}

void post_log(const std::wstring &msg) {
  if (!g_hwnd)
    return;
  auto *copy = new std::wstring(msg);
  if (!PostMessageW(g_hwnd, kMsgLog, 0, reinterpret_cast<LPARAM>(copy))) {
    delete copy;
  }
}

void post_progress(int pct) {
  if (g_hwnd) {
    PostMessageW(g_hwnd, kMsgProgress, static_cast<WPARAM>(pct), 0);
  }
}

void append_log_ui(const std::wstring &msg) {
  if (!g_log_edit)
    return;
  const int len = GetWindowTextLengthW(g_log_edit);
  SendMessageW(g_log_edit, EM_SETSEL, static_cast<WPARAM>(len),
               static_cast<LPARAM>(len));
  std::wstring line = msg + L"\r\n";
  SendMessageW(g_log_edit, EM_REPLACESEL, FALSE,
               reinterpret_cast<LPARAM>(line.c_str()));
}

bool validate_elf_header(const std::vector<uint8_t> &data) {
  return data.size() >= 4 && data[0] == 0x7F && data[1] == 'E' &&
         data[2] == 'L' && data[3] == 'F';
}

bool read_file_bytes(const std::wstring &path, std::vector<uint8_t> &out,
                     std::wstring &err) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    err = L"Cannot open file (error " + std::to_wstring(GetLastError()) + L").";
    return false;
  }

  LARGE_INTEGER sz{};
  if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0) {
    CloseHandle(h);
    err = L"File is empty or unreadable.";
    return false;
  }
  if (sz.QuadPart > 256LL * 1024 * 1024) {
    CloseHandle(h);
    err = L"File is larger than 256 MB.";
    return false;
  }

  out.resize(static_cast<size_t>(sz.QuadPart));
  size_t total = 0;
  while (total < out.size()) {
    DWORD chunk = 0;
    const DWORD to_read = static_cast<DWORD>(
        std::min<size_t>(out.size() - total, 1024 * 1024));
    if (!ReadFile(h, out.data() + total, to_read, &chunk, nullptr)) {
      CloseHandle(h);
      err = L"Failed reading file (error " + std::to_wstring(GetLastError()) +
            L").";
      return false;
    }
    if (chunk == 0)
      break;
    total += chunk;
  }
  CloseHandle(h);
  out.resize(total);
  return !out.empty();
}

bool send_payload_tcp(const std::string &ip, uint16_t port,
                      const std::vector<uint8_t> &data,
                      const std::function<void(int)> &on_progress,
                      std::wstring &err) {
  WSADATA wsa{};
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
    err = L"WSAStartup failed.";
    return false;
  }

  struct addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_protocol = IPPROTO_TCP;

  char port_str[16];
  std::snprintf(port_str, sizeof(port_str), "%u", static_cast<unsigned>(port));

  struct addrinfo *res = nullptr;
  const int gai = getaddrinfo(ip.c_str(), port_str, &hints, &res);
  if (gai != 0 || !res) {
    WSACleanup();
    err = L"Invalid IP or hostname.";
    return false;
  }

  SOCKET sock = INVALID_SOCKET;
  int last_wsa_err = 0;
  for (struct addrinfo *p = res; p != nullptr; p = p->ai_next) {
    sock = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (sock == INVALID_SOCKET) {
      last_wsa_err = WSAGetLastError();
      continue;
    }
    DWORD timeout_ms = 5000;
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO,
               reinterpret_cast<const char *>(&timeout_ms),
               sizeof(timeout_ms));
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char *>(&timeout_ms),
               sizeof(timeout_ms));

    if (connect(sock, p->ai_addr, static_cast<int>(p->ai_addrlen)) == 0) {
      break;
    }
    last_wsa_err = WSAGetLastError();
    closesocket(sock);
    sock = INVALID_SOCKET;
  }
  freeaddrinfo(res);

  if (sock == INVALID_SOCKET) {
    WSACleanup();
    err = L"Connection failed (WSA error " + std::to_wstring(last_wsa_err) +
          L"). Is elfldr listening on port " + std::to_wstring(port) + L"?";
    return false;
  }

  size_t sent_total = 0;
  int last_pct = -1;
  while (sent_total < data.size()) {
    const int chunk = static_cast<int>(
        std::min<size_t>(data.size() - sent_total, 64 * 1024));
    const int n = send(
        sock, reinterpret_cast<const char *>(data.data() + sent_total), chunk,
        0);
    if (n <= 0) {
      last_wsa_err = WSAGetLastError();
      closesocket(sock);
      WSACleanup();
      err = L"Send interrupted (WSA error " + std::to_wstring(last_wsa_err) +
            L").";
      return false;
    }
    sent_total += static_cast<size_t>(n);
    const int pct = static_cast<int>((sent_total * 100ULL) / data.size());
    if (pct != last_pct) {
      last_pct = pct;
      if (on_progress)
        on_progress(pct);
    }
  }

  shutdown(sock, SD_SEND);
  closesocket(sock);
  WSACleanup();
  return true;
}

void start_send_worker(std::wstring ip_w, std::wstring port_w,
                       std::wstring path_w) {
  if (g_sending.exchange(true))
    return;

  EnableWindow(g_send_btn, FALSE);
  EnableWindow(g_browse_btn, FALSE);
  SetWindowTextW(g_status_lbl, L"Sending payload...");
  SendMessageW(g_progress, PBM_SETPOS, 0, 0);

  std::thread([ip_w = std::move(ip_w), port_w = std::move(port_w),
               path_w = std::move(path_w)]() {
    bool ok = false;
    std::wstring final_status;

    const long port_val = std::wcstol(port_w.c_str(), nullptr, 10);
    if (ip_w.empty()) {
      final_status = L"Error: Enter your PS5 IP address.";
      post_log(final_status);
    } else if (port_val <= 0 || port_val > 65535) {
      final_status = L"Error: Port must be between 1 and 65535.";
      post_log(final_status);
    } else if (path_w.empty()) {
      final_status = L"Error: Select an .elf payload file.";
      post_log(final_status);
    } else {
      std::vector<uint8_t> bytes;
      std::wstring err;
      if (!read_file_bytes(path_w, bytes, err)) {
        final_status = L"Error: " + err;
        post_log(final_status);
      } else {
        if (!validate_elf_header(bytes)) {
          post_log(L"Warning: File does not start with ELF magic (0x7F 'ELF'). Sending anyway...");
        }
        post_log(L"Connecting to " + ip_w + L":" + port_w + L" (" +
                 std::to_wstring(bytes.size()) + L" bytes)...");
        const bool sent = send_payload_tcp(
            wide_to_utf8(ip_w), static_cast<uint16_t>(port_val), bytes,
            [](int pct) { post_progress(pct); }, err);
        if (sent) {
          ok = true;
          post_progress(100);
          final_status = L"Success! Sent " + std::to_wstring(bytes.size()) +
                         L" bytes to " + ip_w + L":" + port_w;
          post_log(final_status);
        } else {
          final_status = L"Failed: " + err;
          post_log(final_status);
        }
      }
    }

    auto *msg = new std::wstring(final_status);
    if (!PostMessageW(g_hwnd, kMsgDone, ok ? 1 : 0,
                      reinterpret_cast<LPARAM>(msg))) {
      delete msg;
    }
  }).detach();
}

void browse_for_elf() {
  wchar_t file_buf[MAX_PATH] = {};
  const std::wstring cur = get_window_text(g_file_edit);
  if (!cur.empty() && cur.size() < MAX_PATH) {
    std::wcsncpy(file_buf, cur.c_str(), MAX_PATH - 1);
  }

  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = g_hwnd;
  ofn.lpstrFilter =
      L"PS5 ELF Payloads (*.elf;*.bin)\0*.elf;*.bin\0All Files (*.*)\0*.*\0";
  ofn.lpstrFile = file_buf;
  ofn.nMaxFile = MAX_PATH;
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
  ofn.lpstrTitle = L"Select PS5 Payload (.elf)";

  if (GetOpenFileNameW(&ofn)) {
    SetWindowTextW(g_file_edit, file_buf);
  }
}

void draw_button(const DRAWITEMSTRUCT *dis) {
  if (!dis)
    return;
  const bool is_send = (dis->CtlID == kIdSendBtn);
  const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
  const bool pressed = (dis->itemState & ODS_SELECTED) != 0;

  COLORREF bg = is_send ? kColAccent : kColSecondary;
  if (disabled) {
    bg = RGB(45, 65, 105);
  } else if (pressed) {
    bg = is_send ? RGB(20, 82, 204) : RGB(18, 44, 96);
  }

  HBRUSH br = CreateSolidBrush(bg);
  FillRect(dis->hDC, &dis->rcItem, br);
  DeleteObject(br);

  HPEN pen = CreatePen(PS_SOLID, 1, is_send ? kColAccentHover : RGB(64, 118, 210));
  HGDIOBJ old_pen = SelectObject(dis->hDC, pen);
  HGDIOBJ old_br = SelectObject(dis->hDC, GetStockObject(NULL_BRUSH));
  Rectangle(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right,
            dis->rcItem.bottom);
  SelectObject(dis->hDC, old_br);
  SelectObject(dis->hDC, old_pen);
  DeleteObject(pen);

  wchar_t text[128] = {};
  GetWindowTextW(dis->hwndItem, text, 128);
  SetBkMode(dis->hDC, TRANSPARENT);
  SetTextColor(dis->hDC, disabled ? RGB(180, 195, 220) : kColWhite);
  HGDIOBJ old_font = SelectObject(dis->hDC, g_font_ui);
  RECT rc = dis->rcItem;
  DrawTextW(dis->hDC, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  SelectObject(dis->hDC, old_font);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
  case WM_CREATE: {
    g_brush_bg = CreateSolidBrush(kColBg);
    g_brush_surface = CreateSolidBrush(kColSurface);

    g_font_title = CreateFontW(22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_font_ui = CreateFontW(16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_font_mono = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              FIXED_PITCH | FF_MODERN, L"Consolas");

    auto make_label = [&](const wchar_t *txt, int x, int y, int w, int h,
                          HFONT fnt, int id = 0) -> HWND {
      HWND ctl = CreateWindowExW(
          0, L"STATIC", txt, WS_CHILD | WS_VISIBLE, x, y, w, h, hwnd,
          reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), nullptr, nullptr);
      SendMessageW(ctl, WM_SETFONT, reinterpret_cast<WPARAM>(fnt), TRUE);
      return ctl;
    };

    make_label(L"BBHEN ELF Sender", 20, 14, 340, 28, g_font_title);
    make_label(L"Send .elf payloads to your PS5 (elfldr)", 20, 44, 420, 20,
               g_font_ui);

    make_label(L"PS5 IP Address:", 20, 78, 220, 20, g_font_ui);
    make_label(L"Port:", 350, 78, 100, 20, g_font_ui);

    g_ip_edit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        20, 100, 315, 28, hwnd, reinterpret_cast<HMENU>(kIdIpEdit), nullptr,
        nullptr);
    SendMessageW(g_ip_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_font_ui),
                 TRUE);

    g_port_edit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", kDefaultPort,
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_NUMBER, 350, 100, 110, 28,
        hwnd, reinterpret_cast<HMENU>(kIdPortEdit), nullptr, nullptr);
    SendMessageW(g_port_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_font_ui),
                 TRUE);

    make_label(L"Payload File (.elf) — or drag & drop onto window:", 20, 140,
               440, 20, g_font_ui);

    g_file_edit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        20, 162, 350, 28, hwnd, reinterpret_cast<HMENU>(kIdFileEdit), nullptr,
        nullptr);
    SendMessageW(g_file_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_font_ui),
                 TRUE);

    g_browse_btn = CreateWindowExW(
        0, L"BUTTON", L"Browse...",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_TABSTOP, 380, 162, 80, 28,
        hwnd, reinterpret_cast<HMENU>(kIdBrowseBtn), nullptr, nullptr);

    g_send_btn = CreateWindowExW(
        0, L"BUTTON", L"Send Payload to PS5",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_TABSTOP, 20, 206, 440, 38,
        hwnd, reinterpret_cast<HMENU>(kIdSendBtn), nullptr, nullptr);

    g_progress = CreateWindowExW(
        0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE | PBS_SMOOTH, 20,
        254, 440, 14, hwnd, reinterpret_cast<HMENU>(kIdProgress), nullptr,
        nullptr);
    SendMessageW(g_progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

    g_status_lbl =
        make_label(L"Ready.", 20, 274, 440, 20, g_font_ui, kIdStatusLabel);

    g_log_edit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY |
            WS_VSCROLL,
        20, 300, 440, 110, hwnd, reinterpret_cast<HMENU>(kIdLogEdit), nullptr,
        nullptr);
    SendMessageW(g_log_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_font_mono),
                 TRUE);

    // Load saved settings (or default to BBHEN.elf in the same folder)
    SetWindowTextW(g_ip_edit, read_ini(L"IP", L"192.168.1.100").c_str());
    SetWindowTextW(g_port_edit, read_ini(L"Port", kDefaultPort).c_str());
    std::wstring last_file = read_ini(L"LastFile", L"");
    if (last_file.empty()) {
      std::wstring local_bbhen = get_exe_dir() + L"\\BBHEN.elf";
      if (GetFileAttributesW(local_bbhen.c_str()) != INVALID_FILE_ATTRIBUTES) {
        last_file = local_bbhen;
      }
    }
    SetWindowTextW(g_file_edit, last_file.c_str());
    DragAcceptFiles(hwnd, TRUE);
    append_log_ui(L"BBHEN ELF Sender ready. Default port: 9021.");
    return 0;
  }

  case WM_DROPFILES: {
    HDROP drop = reinterpret_cast<HDROP>(wp);
    wchar_t path[MAX_PATH] = {};
    if (DragQueryFileW(drop, 0, path, MAX_PATH) > 0) {
      SetWindowTextW(g_file_edit, path);
      append_log_ui(std::wstring(L"Selected: ") + path);
    }
    DragFinish(drop);
    return 0;
  }

  case WM_COMMAND:
    switch (LOWORD(wp)) {
    case kIdBrowseBtn:
      browse_for_elf();
      return 0;
    case kIdSendBtn: {
      const std::wstring ip = get_window_text(g_ip_edit);
      const std::wstring port = get_window_text(g_port_edit);
      const std::wstring file = get_window_text(g_file_edit);
      save_settings(ip, port, file);
      start_send_worker(ip, port, file);
      return 0;
    }
    }
    break;

  case WM_DRAWITEM:
    draw_button(reinterpret_cast<const DRAWITEMSTRUCT *>(lp));
    return TRUE;

  case WM_CTLCOLORSTATIC: {
    HDC hdc = reinterpret_cast<HDC>(wp);
    HWND ctl = reinterpret_cast<HWND>(lp);
    const int id = GetDlgCtrlID(ctl);
    if (ctl == g_log_edit) {
      SetTextColor(hdc, kColWhite);
      SetBkColor(hdc, kColSurface);
      return reinterpret_cast<LRESULT>(g_brush_surface);
    }
    SetTextColor(hdc, (id == kIdStatusLabel) ? kColMuted : kColWhite);
    SetBkColor(hdc, kColBg);
    return reinterpret_cast<LRESULT>(g_brush_bg);
  }

  case WM_CTLCOLOREDIT: {
    HDC hdc = reinterpret_cast<HDC>(wp);
    SetTextColor(hdc, kColWhite);
    SetBkColor(hdc, kColSurface);
    return reinterpret_cast<LRESULT>(g_brush_surface);
  }

  case kMsgLog: {
    auto *s = reinterpret_cast<std::wstring *>(lp);
    if (s) {
      append_log_ui(*s);
      delete s;
    }
    return 0;
  }

  case kMsgProgress:
    SendMessageW(g_progress, PBM_SETPOS, wp, 0);
    return 0;

  case kMsgDone: {
    auto *s = reinterpret_cast<std::wstring *>(lp);
    if (s) {
      SetWindowTextW(g_status_lbl, s->c_str());
      delete s;
    }
    EnableWindow(g_send_btn, TRUE);
    EnableWindow(g_browse_btn, TRUE);
    g_sending.store(false);
    return 0;
  }

  case WM_ERASEBKGND: {
    HDC hdc = reinterpret_cast<HDC>(wp);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    FillRect(hdc, &rc, g_brush_bg);
    return 1;
  }

  case WM_DESTROY:
    if (g_ip_edit && g_port_edit && g_file_edit) {
      save_settings(get_window_text(g_ip_edit), get_window_text(g_port_edit),
                    get_window_text(g_file_edit));
    }
    if (g_brush_bg)
      DeleteObject(g_brush_bg);
    if (g_brush_surface)
      DeleteObject(g_brush_surface);
    if (g_font_title)
      DeleteObject(g_font_title);
    if (g_font_ui)
      DeleteObject(g_font_ui);
    if (g_font_mono)
      DeleteObject(g_font_mono);
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

int run_cli(int argc, wchar_t **argv) {
  const std::wstring ip_w = argv[1];
  const std::wstring path_w = argv[2];
  uint16_t port = 9021;
  if (argc >= 4) {
    const long p = std::wcstol(argv[3], nullptr, 10);
    if (p <= 0 || p > 65535) {
      std::fwprintf(stderr, L"Invalid port: %ls\n", argv[3]);
      return 1;
    }
    port = static_cast<uint16_t>(p);
  }

  std::vector<uint8_t> bytes;
  std::wstring err;
  if (!read_file_bytes(path_w, bytes, err)) {
    std::fwprintf(stderr, L"Error: %ls\n", err.c_str());
    return 1;
  }
  if (!send_payload_tcp(wide_to_utf8(ip_w), port, bytes, nullptr, err)) {
    std::fwprintf(stderr, L"Failed: %ls\n", err.c_str());
    return 1;
  }
  std::wprintf(L"Sent %zu bytes to %ls:%u\n", bytes.size(), ip_w.c_str(),
               static_cast<unsigned>(port));
  return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
  int argc = 0;
  LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argv && argc >= 3) {
    const int rc = run_cli(argc, argv);
    LocalFree(argv);
    return rc;
  }
  if (argv)
    LocalFree(argv);

  INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS};
  InitCommonControlsEx(&icc);

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = wnd_proc;
  wc.hInstance = hInstance;
  wc.lpszClassName = kWindowClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  RegisterClassExW(&wc);

  const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
  RECT rc{0, 0, 480, 425};
  AdjustWindowRect(&rc, style, FALSE);

  g_hwnd = CreateWindowExW(
      0, kWindowClass, kAppTitle, style, CW_USEDEFAULT, CW_USEDEFAULT,
      rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, hInstance,
      nullptr);
  if (!g_hwnd)
    return 1;

  ShowWindow(g_hwnd, nCmdShow);
  UpdateWindow(g_hwnd);

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return static_cast<int>(msg.wParam);
}
