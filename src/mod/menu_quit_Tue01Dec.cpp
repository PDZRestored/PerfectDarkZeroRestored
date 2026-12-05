// A Quit entry at the bottom of Rare's main menu (Tue 1 Dec 2026). pdz_menu_quit_Tue01Dec (default on; off = Rare's
// menu exactly as shipped).
//
// MAIN MENU = Rare's GAME MODE scene (aid_darkxui_frontend_menu_gamemode_xur): MISSIONS (y 268), COMBAT ARENA (338),
// OPTIONS (409); a hidden DATADYNE KILLTV entry sits in the navigation chain. The new entry is a DarkXuiValueNavButton
// made like Counter-Op's (counter_op_menu.cpp): Rare's button class, OPTIONS' look (Visual 'DarkButton', size, press
// key), one row under OPTIONS; OPTIONS -> QUIT -> MISSIONS (the list wraps through it). No game value, no press path,
// no info card. Rare's entries keep their names and places.
//
// Selecting it (the DarkXuiValueNavButton press 823FF4C8, hooked in counter_op_menu.cpp) opens Rare's own OK / CANCEL
// box (82400FB0 type 1: aid_darkxui_frontend_menu_notifications_okcancel: the box Rare's ABANDON GAME opens), with
// Rare's words. The box has no selection (A = OK, B = CANCEL, as Rare's): an OK within 0.5 s of it opening is
// ignored, so a doubled or held A never quits. Rare's box takes an OK callback set just before it opens (82401528(function, data); the box copies
// it at its init, 82401758, and its OK, 82401590, calls it): ours is a guest blr (82230D10) that our 82401590 hook
// recognises: the box closes as Rare's do, then the game's windows get WM_CLOSE: the same path as the close button
// and Alt+F4 (perfectdarkzerorecomp_app.h OnWindowCloseRequested, rex_app OnClosing).
//
// pdz_menu_quit_log_Tue01Dec (testing): every XUI scene created (mp_music.cpp's XuiSceneCreate hook hands it here) is
// logged with its element tree, plus a scan of the loaded text tables for quit / exit / confirmation strings.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <fmt/format.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/func.h>
#include <rex/ppc/stack.h>
#include <rex/runtime.h>
#include "hook_profile.h" // pdz_hook_profile (must follow <rex/hook.h>)

REXCVAR_DEFINE_BOOL(pdz_menu_quit_Tue01Dec, true, "Gameplay",
                    "A last entry at the bottom of Rare's main menu (GAME MODE) that quits the game, after Rare's own "
                    "OK / CANCEL box (the one ABANDON GAME uses: B = CANCEL; an OK in its first 0.5 s is ignored). OK closes the game the way the window's close button "
                    "does. Main menu only. false = Rare's menu exactly as shipped")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pdz_menu_quit_log_Tue01Dec, false, "Debug",
                    "Testing: log every menu scene created with its element tree (Id, text, navigation, press path) "
                    "and scan the text tables for quit / exit strings")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REX_EXTERN(__imp__sub_82401590); // the OK / CANCEL box's OK (this): calls its callback (+36) with (user +44, data +40), closes
REX_EXTERN(sub_82401528);        // the next message box's OK callback (function, data): 823B50D0's way
REX_EXTERN(sub_82400FB0);        // message box (user, text object, caption object, type: 1 = okcancel)
REX_EXTERN(sub_8239BCD8);        // a string by id ((table << 16) | index) -> UTF-16 pointer or 0 (table not loaded)
REX_EXTERN(sub_8262E740);        // Rare's string object: init empty (object)
REX_EXTERN(sub_8262F330);        // assign (object, UTF-16, length, 1)
REX_EXTERN(sub_8262ED18);        // free a string buffer
REX_EXTERN(sub_827865B8);        // XuiCreateObject(class, &h)
REX_EXTERN(sub_8278A3B8);        // XuiElementAddChild(parent, child)
REX_EXTERN(sub_8278E870);        // init a created element like a loaded one (h, 0)
REX_EXTERN(sub_8278A4C8);        // first child (h, &out)
REX_EXTERN(sub_8278A5B8);        // next sibling (h, &out)
REX_EXTERN(sub_8277B7F8);        // property id by name (h, name, &id)
REX_EXTERN(sub_8277F928);        // get property (h, id, 0, &val)
REX_EXTERN(sub_8277FA28);        // set property (h, id, 0, &val)
REX_EXTERN(sub_82794EC0);        // XUIElementPropVal clear
REX_EXTERN(sub_827950E0);        // XUIElementPropVal set string

namespace
{
  constexpr uint32_t kPropValSize = 20, kPropString = 5, kPropVector = 7, kPropUint = 2, kPropInt = 1;
  constexpr uint32_t kFrontendUser = 0x82E74070; // +20: the frontend's user (255 = none)
  constexpr uint32_t kSentinel = 0x82230D10;     // a guest 'blr': our box's OK callback (the 82401590 hook acts on it)
  constexpr uint32_t kPendingCallback = 0x82E2F614; // 82401528's slot: the next box's OK callback (+24: its data)
  constexpr const char *kAnchorId = "Options", *kButtonId = "QuitGame", *kTopId = "MissionMode";
  constexpr const char *kCopiedProps[] = {"Visual", "Width", "Height", "Anchor", "Pivot", "Scale", "Opacity", "Show",
                                          "ClipChildren", "BlendMode", "ColorWriteFlags", "Tab", "PressKey",
                                          "StayVisible", "SrcTransIndex", "DestTransIndex"};
  // Rare's own words (frontend table, found by the string scan, pdz_menu_quit_log_Tue01Dec; unused by the shipped
  // menus): 0x201CF "Quit Game" (the entry, in capitals as Rare's entries are, and the box's caption, as Rare's
  // "Abandon Game" box has it) and 0x201C2 "Are you sure you want to quit the game?". Ours only if the table is missing.
  constexpr uint32_t kRareQuitLabel = 0x201CF, kRareQuestion = 0x201C2, kRareCaption = 0x201CF;
  // Rare's OK / CANCEL box has no selection (A = OK, B = CANCEL; Rare's ABANDON GAME box is the same): an OK sooner
  // than this after the box opened is ignored, so a doubled or held A never quits.
  constexpr uint64_t kOkGuardMs = 500;

  bool g_box_names_logged = false, g_strings_logged = false;
  uint64_t g_box_opened_ms = 0;
  bool g_quitting = false;

  bool Log() { return REXCVAR_GET(pdz_menu_quit_log_Tue01Dec); }

  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    const uint8_t *p = base + a;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  void Store32(uint8_t *base, uint32_t a, uint32_t v)
  {
    base[a] = uint8_t(v >> 24);
    base[a + 1] = uint8_t(v >> 16);
    base[a + 2] = uint8_t(v >> 8);
    base[a + 3] = uint8_t(v);
  }
  bool Ptr(uint32_t a) { return a >= 0x10000u; }

  std::u16string ReadWide(const uint8_t *base, uint32_t address, size_t max = 256)
  {
    std::u16string text;
    for (size_t i = 0; Ptr(address) && i < max; ++i)
    {
      const char16_t c = char16_t(base[address + i * 2] << 8 | base[address + i * 2 + 1]);
      if (!c)
      {
        break;
      }
      text += c;
    }
    return text;
  }
  std::u16string Wide(const std::string &ascii) { return std::u16string(ascii.begin(), ascii.end()); }
  std::string Ascii(const std::u16string &text)
  {
    std::string out;
    for (char16_t c : text)
    {
      out += c < 0x80 ? char(c) : '?';
    }
    return out;
  }
  std::u16string Upper(std::u16string s)
  {
    for (char16_t &c : s)
    {
      if (c >= u'a' && c <= u'z')
      {
        c = char16_t(c - 32);
      }
    }
    return s;
  }
  uint32_t PushWide(PPCContext &frame, uint8_t *base, const std::u16string &text)
  {
    std::string bytes;
    for (char16_t c : text)
    {
      bytes += char(c >> 8);
      bytes += char(c & 0xFF);
    }
    bytes.append(2, '\0');
    return rex::ppc::stack_push(frame, base, bytes.data(), uint32_t(bytes.size()));
  }
  // A string in guest memory that may be UTF-16 or ASCII.
  std::string AnyString(const uint8_t *base, uint32_t a)
  {
    if (!Ptr(a))
    {
      return {};
    }
    if (base[a] == 0 && base[a + 1] != 0)
    {
      return Ascii(ReadWide(base, a, 128));
    }
    std::string s;
    for (uint32_t i = 0; i < 128 && base[a + i]; ++i)
    {
      s += char(base[a + i]);
    }
    return s;
  }

  std::u16string RareText(PPCContext &ctx, uint8_t *base, uint32_t id)
  {
    if (!id)
    {
      return {};
    }
    rex::CallFrame frame(ctx);
    frame.ctx.r3.u64 = id;
    sub_8239BCD8(frame.ctx, base);
    return ReadWide(base, frame.ctx.r3.u32);
  }

  struct Xui
  {
    rex::CallFrame frame;
    uint8_t *base;
    uint32_t val, out;
    Xui(PPCContext &ctx, uint8_t *b) : frame(ctx), base(b)
    {
      val = rex::ppc::stack_push(frame.ctx, base, std::string(kPropValSize, '\0').data(), kPropValSize);
      out = rex::ppc::stack_push<uint32_t>(frame.ctx, base, 0);
    }
    uint32_t PropId(uint32_t h, const std::string &name)
    {
      const uint32_t saved = frame.ctx.r1.u32;
      Store32(base, out, 0xFFFFFFFFu);
      frame.ctx.r3.u64 = h;
      frame.ctx.r4.u64 = PushWide(frame.ctx, base, Wide(name));
      frame.ctx.r5.u64 = out;
      sub_8277B7F8(frame.ctx, base);
      frame.ctx.r1.u32 = saved;
      return int32_t(frame.ctx.r3.u32) < 0 ? 0xFFFFFFFFu : Load32(base, out);
    }
    void Clear()
    {
      frame.ctx.r3.u64 = val;
      sub_82794EC0(frame.ctx, base);
    }
    bool Get(uint32_t h, const std::string &name)
    {
      std::memset(base + val, 0, kPropValSize);
      const uint32_t id = PropId(h, name);
      if (id == 0xFFFFFFFFu)
      {
        return false;
      }
      frame.ctx.r3.u64 = h;
      frame.ctx.r4.u64 = id;
      frame.ctx.r5.u64 = 0;
      frame.ctx.r6.u64 = val;
      sub_8277F928(frame.ctx, base);
      return int32_t(frame.ctx.r3.u32) >= 0;
    }
    bool Set(uint32_t h, const std::string &name)
    {
      const uint32_t id = PropId(h, name);
      if (id == 0xFFFFFFFFu)
      {
        return false;
      }
      frame.ctx.r3.u64 = h;
      frame.ctx.r4.u64 = id;
      frame.ctx.r5.u64 = 0;
      frame.ctx.r6.u64 = val;
      sub_8277FA28(frame.ctx, base);
      return int32_t(frame.ctx.r3.u32) >= 0;
    }
    std::string GetString(uint32_t h, const std::string &name)
    {
      std::string s;
      if (Get(h, name) && Load32(base, val) == kPropString)
      {
        s = Ascii(ReadWide(base, Load32(base, val + 4)));
      }
      Clear();
      return s;
    }
    // Any property as text (strings, numbers, vectors): the log.
    std::string Show(uint32_t h, const std::string &name)
    {
      std::string s;
      if (Get(h, name))
      {
        const uint32_t type = Load32(base, val);
        if (type == kPropString)
        {
          s = Ascii(ReadWide(base, Load32(base, val + 4)));
        }
        else if (type == kPropVector)
        {
          float f[3];
          for (int i = 0; i < 3; ++i)
          {
            const uint32_t bits = Load32(base, val + 4 + i * 4);
            std::memcpy(&f[i], &bits, 4);
          }
          s = fmt::format("({:.0f} {:.0f})", f[0], f[1]);
        }
        else if (type == kPropUint || type == kPropInt)
        {
          s = fmt::format("{}", int32_t(Load32(base, val + 4)));
        }
        else if (type != 0)
        {
          s = fmt::format("type{}:{:08X}", type, Load32(base, val + 4));
        }
      }
      Clear();
      return s;
    }
    bool SetText(uint32_t h, const std::string &name, const std::u16string &text)
    {
      const uint32_t saved = frame.ctx.r1.u32;
      frame.ctx.r3.u64 = val;
      frame.ctx.r4.u64 = PushWide(frame.ctx, base, text);
      sub_827950E0(frame.ctx, base);
      frame.ctx.r1.u32 = saved;
      const bool ok = Set(h, name);
      Clear();
      return ok;
    }
    bool SetString(uint32_t h, const std::string &name, const std::string &text) { return SetText(h, name, Wide(text)); }
    bool GetPosition(uint32_t h, float pos[3])
    {
      const bool ok = Get(h, "Position") && Load32(base, val) == kPropVector;
      for (int i = 0; ok && i < 3; ++i)
      {
        const uint32_t bits = Load32(base, val + 4 + i * 4);
        std::memcpy(&pos[i], &bits, 4);
      }
      Clear();
      return ok;
    }
    bool SetPosition(uint32_t h, const float pos[3])
    {
      std::memset(base + val, 0, kPropValSize);
      Store32(base, val, kPropVector);
      for (int i = 0; i < 3; ++i)
      {
        uint32_t bits;
        std::memcpy(&bits, &pos[i], 4);
        Store32(base, val + 4 + i * 4, bits);
      }
      return Set(h, "Position");
    }
    void Copy(uint32_t from, uint32_t to, const std::string &name)
    {
      if (Get(from, name))
      {
        Set(to, name);
      }
      Clear();
    }
    uint32_t Create(const std::string &cls)
    {
      const uint32_t saved = frame.ctx.r1.u32;
      Store32(base, out, 0);
      frame.ctx.r3.u64 = PushWide(frame.ctx, base, Wide(cls));
      frame.ctx.r4.u64 = out;
      sub_827865B8(frame.ctx, base);
      frame.ctx.r1.u32 = saved;
      return int32_t(frame.ctx.r3.u32) < 0 ? 0 : Load32(base, out);
    }
    uint32_t Child(uint32_t h, bool first)
    {
      Store32(base, out, 0);
      frame.ctx.r3.u64 = h;
      frame.ctx.r4.u64 = out;
      if (first)
      {
        sub_8278A4C8(frame.ctx, base);
      }
      else
      {
        sub_8278A5B8(frame.ctx, base);
      }
      return int32_t(frame.ctx.r3.u32) < 0 ? 0 : Load32(base, out);
    }
    std::vector<uint32_t> Children(uint32_t h)
    {
      std::vector<uint32_t> list;
      for (uint32_t c = Child(h, true); c && list.size() < 256; c = Child(c, false))
      {
        list.push_back(c);
      }
      return list;
    }
  };

  uint32_t Find(Xui &x, uint32_t h, const std::string &id, uint32_t &parent, int depth = 0)
  {
    for (uint32_t c : depth > 8 ? std::vector<uint32_t>{} : x.Children(h))
    {
      if (x.GetString(c, "Id") == id)
      {
        parent = h;
        return c;
      }
      if (const uint32_t found = Find(x, c, id, parent, depth + 1))
      {
        return found;
      }
    }
    return 0;
  }

  void Dump(Xui &x, uint32_t h, int depth, int &lines)
  {
    for (uint32_t c : depth > 8 ? std::vector<uint32_t>{} : x.Children(h))
    {
      if (++lines > 400)
      {
        return;
      }
      std::string line = fmt::format("{:>{}}{:08X} id '{}'", "", depth * 2, c, x.Show(c, "Id"));
      for (const char *p : {"Text", "NavUp", "NavDown", "PressPath", "GameValue", "ButtonValue", "Position", "Visual",
                            "InfoScene", "PressKey", "DefaultFocus"})
      {
        const std::string v = x.Show(c, p);
        if (!v.empty())
        {
          line += fmt::format(" {}='{}'", p, v);
        }
      }
      REXLOG_INFO("pdz_menu_quit: {}", line);
      Dump(x, c, depth + 1, lines);
    }
  }

  // The string scan (log only): every loaded table's strings that read like a quit / exit / confirmation.
  void ScanStrings(PPCContext &ctx, uint8_t *base)
  {
    int found = 0;
    for (uint32_t table = 0; table < 16; ++table)
    {
      int empty_run = 0;
      for (uint32_t index = 0; index < 4096 && empty_run < 300; ++index)
      {
        const std::u16string s = RareText(ctx, base, (table << 16) | index);
        empty_run = s.empty() ? empty_run + 1 : 0;
        const std::u16string u = Upper(s);
        for (const char16_t *w : {u"QUIT", u"EXIT", u"ABANDON", u"ARE YOU SURE", u"DASHBOARD", u"DESKTOP", u"LEAVE"})
        {
          if (u.find(w) != std::u16string::npos && found < 200)
          {
            ++found;
            REXLOG_INFO("pdz_menu_quit: string {:05X} = '{}'", (table << 16) | index, Ascii(s.substr(0, 160)));
            break;
          }
        }
      }
    }
    REXLOG_INFO("pdz_menu_quit: string scan done: {} candidate(s)", found);
  }

  // MAIN MENU (GAME MODE): the Quit entry under OPTIONS, the last one; the list wraps through it.
  void AddButton(PPCContext &ctx, uint8_t *base, uint32_t scene)
  {
    Xui x(ctx, base);
    uint32_t parent = 0, unused = 0, top_parent = 0;
    const uint32_t anchor = Find(x, scene, kAnchorId, parent);
    const uint32_t top = Find(x, scene, kTopId, top_parent);
    if (!anchor || !top || Find(x, scene, kButtonId, unused))
    {
      REXLOG_INFO("pdz_menu_quit: GAME MODE {}",
                  anchor && top ? "already has the entry" : "has no OPTIONS / MISSIONS button: no entry");
      return;
    }
    float at[3], first[3];
    if (!x.GetPosition(anchor, at) || !x.GetPosition(top, first))
    {
      return;
    }
    // Rare's rows: MISSIONS 268, COMBAT ARENA 338, OPTIONS 409: one row = (OPTIONS - MISSIONS) / 2.
    float spacing = (at[1] - first[1]) / 2.0f;
    if (!(spacing > 30.0f && spacing < 120.0f))
    {
      spacing = 70.5f;
    }
    const uint32_t button = x.Create("DarkXuiValueNavButton");
    if (!button)
    {
      REXLOG_WARN("pdz_menu_quit: couldn't create the Quit button");
      return;
    }
    for (const char *name : kCopiedProps)
    {
      x.Copy(anchor, button, name);
    }
    std::u16string label = Upper(RareText(ctx, base, kRareQuitLabel));
    if (label.empty())
    {
      label = u"QUIT GAME";
    }
    x.SetString(button, "Id", kButtonId);
    x.SetText(button, "Text", label);
    const float pos[3] = {at[0], at[1] + spacing, at[2]};
    x.SetPosition(button, pos);
    // OPTIONS -> QUIT -> (OPTIONS' old down: MISSIONS); MISSIONS' up -> QUIT
    x.SetString(button, "NavUp", kAnchorId);
    x.SetString(button, "NavDown", x.GetString(anchor, "NavDown"));
    x.SetString(anchor, "NavDown", kButtonId);
    x.SetString(top, "NavUp", kButtonId);
    x.frame.ctx.r3.u64 = parent;
    x.frame.ctx.r4.u64 = button;
    sub_8278A3B8(x.frame.ctx, x.base);
    x.frame.ctx.r3.u64 = button;
    x.frame.ctx.r4.u64 = 0;
    sub_8278E870(x.frame.ctx, x.base);
    REXLOG_INFO("pdz_menu_quit: '{}' added under OPTIONS at y {:.0f} (row {:.1f}; {} label)", Ascii(label), pos[1],
                spacing, kRareQuitLabel ? "Rare's" : "our");
  }

  void StringObject(PPCContext &frame, uint8_t *base, uint32_t object, const std::u16string &text)
  {
    const uint32_t chars = PushWide(frame, base, text);
    frame.r3.u64 = object;
    sub_8262E740(frame, base);
    frame.r3.u64 = object;
    frame.r4.u64 = chars;
    frame.r5.u64 = text.size();
    frame.r6.u64 = 1;
    sub_8262F330(frame, base);
  }

  // Rare's OK / CANCEL box (type 1), the question and the caption.
  void OpenBox(PPCContext &ctx, uint8_t *base)
  {
    rex::CallFrame frame(ctx);
    std::u16string question = RareText(frame.ctx, base, kRareQuestion);
    std::u16string caption = RareText(frame.ctx, base, kRareCaption);
    if (question.empty())
    {
      question = u"Quit to desktop?";
    }
    if (caption.empty())
    {
      caption = u"QUIT GAME";
    }
    const uint32_t message = rex::ppc::stack_push(frame.ctx, base, std::string(12, '\0').data(), 12);
    const uint32_t title = rex::ppc::stack_push(frame.ctx, base, std::string(12, '\0').data(), 12);
    StringObject(frame.ctx, base, message, question);
    StringObject(frame.ctx, base, title, caption);
    frame.ctx.r3.u64 = kSentinel;
    frame.ctx.r4.u64 = 0;
    sub_82401528(frame.ctx, base);
    const uint8_t user = base[kFrontendUser + 20];
    g_box_opened_ms = GetTickCount64();
    frame.ctx.r3.u64 = user == 255 ? 0 : user;
    frame.ctx.r4.u64 = message;
    frame.ctx.r5.u64 = title;
    frame.ctx.r6.u64 = 1;
    sub_82400FB0(frame.ctx, base);
    for (const uint32_t object : {message, title})
    {
      const uint32_t buffer = Load32(base, object);
      if (buffer && Load32(base, object + 8) != 0xFFFFFFFFu)
      {
        frame.ctx.r3.u64 = buffer;
        sub_8262ED18(frame.ctx, base);
      }
    }
    REXLOG_INFO("pdz_menu_quit: QUIT chosen: Rare's OK / CANCEL box opened");
  }

  void CloseGame()
  {
    if (g_quitting)
    {
      return;
    }
    g_quitting = true;
    REXLOG_INFO("pdz_menu_quit: OK: the game closes the way the window's close button does");
    EnumWindows(
        [](HWND hwnd, LPARAM) -> BOOL {
          DWORD pid = 0;
          GetWindowThreadProcessId(hwnd, &pid);
          if (pid == GetCurrentProcessId() && IsWindowVisible(hwnd))
          {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
          }
          return TRUE;
        },
        0);
  }
} // namespace

bool PdzMenuQuitSceneWanted() { return REXCVAR_GET(pdz_menu_quit_Tue01Dec) || Log(); }

// From mp_music.cpp's XuiSceneCreate hook, after Rare's create succeeded.
void PdzMenuQuitSceneCreated(PPCContext &ctx, uint8_t *base, const std::string &path, uint32_t scene)
{
  if (!scene)
  {
    return;
  }
  if (REXCVAR_GET(pdz_menu_quit_Tue01Dec) && path.find("frontend_menu_gamemode") != std::string::npos)
  {
    if (Log() && !g_strings_logged)
    {
      g_strings_logged = true;
      ScanStrings(ctx, base);
    }
    AddButton(ctx, base, scene);
  }
  if (!Log())
  {
    return;
  }
  if (!g_box_names_logged)
  {
    g_box_names_logged = true;
    for (const uint32_t a : {0x820B3DA8u, 0x820B3E00u, 0x820B3E70u, 0x820B3ED8u, 0x820B3F38u, 0x820B3FA0u, 0x820B3FD4u,
                             0x820B4008u})
    {
      REXLOG_INFO("pdz_menu_quit: message box string {:08X} = '{}'", a, AnyString(base, a));
    }
  }
  REXLOG_INFO("pdz_menu_quit: scene '{}' -> {:08X}", path, scene);
  Xui x(ctx, base);
  int lines = 0;
  Dump(x, scene, 1, lines);
}

// DarkXuiValueNavButton press (counter_op_menu.cpp's hook asks first): true = it was our Quit entry (Rare's press
// handler is not called: the entry has no game value and no press path).
bool PdzMenuQuitPress(PPCContext &ctx, uint8_t *base, uint32_t self)
{
  if (!REXCVAR_GET(pdz_menu_quit_Tue01Dec) || !Ptr(self) || !Ptr(Load32(base, self + 4)))
  {
    return false;
  }
  std::string id;
  {
    PPCContext copy = ctx;
    Xui x(copy, base);
    id = x.GetString(Load32(base, self + 4), "Id");
  }
  if (id != kButtonId)
  {
    return false;
  }
  // A second press before Rare's box has taken the focus (it reaches the menu for a few frames) would ask for a
  // second box: Rare's box code then leaves the menu without input. One box a second.
  if (GetTickCount64() - g_box_opened_ms < 1000)
  {
    REXLOG_INFO("pdz_menu_quit: QUIT pressed again while the box opens: ignored");
    return true;
  }
  OpenBox(ctx, base);
  return true;
}

#if !PDZ_COUNTEROP
REX_EXTERN(__imp__sub_823FF4C8);
REX_HOOK_RAW(sub_823FF4C8)
{
  if (PdzMenuQuitPress(ctx, base, ctx.r3.u32))
  {
    return;
  }
  __imp__sub_823FF4C8(ctx, base);
}
#endif

// The OK / CANCEL box's OK (82401590, found by a call trace: A on the box): our box's callback is the sentinel: no
// guest call; the box closes as Rare's do, then the game closes.
REX_HOOK_RAW(sub_82401590)
{
  const uint32_t box = ctx.r3.u32;
  // ours: the box holds our callback, or (an OK in the box's first frames, before its init copied it) Rare's pending
  // callback slot (0x82E2F614, 82401528's) still does
  const bool ours = Ptr(box) && (Load32(base, box + 36) == kSentinel ||
                                 (Load32(base, box + 36) == 0 && Load32(base, kPendingCallback) == kSentinel));
  if (Log())
  {
    REXLOG_INFO("pdz_menu_quit: box OK (82401590): box {:08X} callback {:08X} data {:08X} pending {:08X} -> {}", box,
                Ptr(box) ? Load32(base, box + 36) : 0, Ptr(box) ? Load32(base, box + 40) : 0,
                Load32(base, kPendingCallback), ours ? "ours" : "Rare's");
  }
  if (ours)
  {
    const uint64_t since = GetTickCount64() - g_box_opened_ms;
    if (since < kOkGuardMs)
    {
      REXLOG_INFO("pdz_menu_quit: OK {} ms after the box opened: ignored (the box stays)", since);
      ctx.r3.u64 = 1; // handled
      return;
    }
    Store32(base, box + 36, 0);
  }
  __imp__sub_82401590(ctx, base);
  if (ours)
  {
    CloseGame();
  }
}

