// SPDX-FileCopyrightText: 2019-2026 Connor McLaughlin <stenzek@gmail.com>
// SPDX-License-Identifier: CC-BY-NC-ND-4.0

#include "guncon.h"
#include "gpu.h"
#include "mame_hooker_proxy.h"
#include "system.h"
#include "video_thread.h"

#include "util/imgui_manager.h"
#include "util/input_manager.h"
#include "util/state_wrapper.h"
#include "util/translation.h"

#include "common/assert.h"
#include "common/gsvector_formatter.h"
#include "common/log.h"
#include "common/path.h"
#include "common/string_util.h"

#include "IconsPromptFont.h"

#include <array>
#include <cstring>

LOG_CHANNEL(Controller);

static constexpr std::array<u8, static_cast<size_t>(GunCon::Binding::ButtonCount)> s_button_indices = {{13, 3, 14}};

GunCon::GunCon(u32 index) : Controller(index)
{
}

GunCon::~GunCon()
{
  CloseGun4IRSerial();

  if (!m_cursor_path.empty())
  {
    const u32 cursor_index = GetSoftwarePointerIndex();
    if (cursor_index < InputManager::MAX_SOFTWARE_CURSORS)
      ImGuiManager::ClearSoftwareCursor(cursor_index);
  }
}

ControllerType GunCon::GetType() const
{
  return ControllerType::GunCon;
}

void GunCon::Reset()
{
  m_transfer_state = TransferState::Idle;
}

bool GunCon::DoState(StateWrapper& sw, bool apply_input_state)
{
  if (!Controller::DoState(sw, apply_input_state))
    return false;

  u16 button_state = m_button_state;
  u16 position_x = m_position_x;
  u16 position_y = m_position_y;
  sw.Do(&button_state);
  sw.Do(&position_x);
  sw.Do(&position_y);
  if (apply_input_state)
  {
    m_button_state = button_state;
    m_position_x = position_x;
    m_position_y = position_y;
  }

  sw.Do(&m_transfer_state);
  return true;
}

float GunCon::GetBindState(u32 index) const
{
  if (index >= s_button_indices.size())
    return 0.0f;

  const u32 bit = s_button_indices[index];
  return static_cast<float>(((m_button_state >> bit) & 1u) ^ 1u);
}

void GunCon::SetBindState(u32 index, float value)
{
  const bool pressed = (value >= 0.5f);
  if (index == static_cast<u32>(Binding::Inventory))
  {
    SetBindState(static_cast<u32>(Binding::A), value);
    SetBindState(static_cast<u32>(Binding::B), value);
    return;
  }
  if (index == static_cast<u32>(Binding::Options))
  {
    SetBindState(static_cast<u32>(Binding::Trigger), value);
    SetBindState(static_cast<u32>(Binding::A), value);
    SetBindState(static_cast<u32>(Binding::B), value);
    return;
  }
  if (index == static_cast<u32>(Binding::TriggerA))
  {
    SetBindState(static_cast<u32>(Binding::Trigger), value);
    SetBindState(static_cast<u32>(Binding::A), value);
    return;
  }

  if (index == static_cast<u32>(Binding::ShootOffscreen))
  {
    if (m_shoot_offscreen != pressed)
    {
      m_shoot_offscreen = pressed;
      SetBindState(static_cast<u32>(Binding::Trigger), pressed);
    }

    return;
  }
  else if (index >= static_cast<u32>(Binding::ButtonCount))
  {
    if (index >= static_cast<u32>(Binding::BindingCount) || !m_has_relative_binds)
      return;

    if (m_relative_pos[index - static_cast<u32>(Binding::RelativeLeft)] != value)
    {
      m_relative_pos[index - static_cast<u32>(Binding::RelativeLeft)] = value;
      UpdateSoftwarePointerPosition();
    }

    return;
  }

  if (pressed)
  {
    m_button_state &= ~(u16(1) << s_button_indices[static_cast<u8>(index)]);
  }
  else
  {
    m_button_state |= u16(1) << s_button_indices[static_cast<u8>(index)];
  }

  if (index == static_cast<u32>(Binding::Trigger))
  {
    MameHookerProxy::GetInstance().SendState("TriggerPress_P" + std::to_string(m_index + 1u), pressed ? 1 : 0);
    if (pressed)
    {
      MameHookerProxy::GetInstance().Gunshot(m_index);
      SendGun4IRRecoil();
    }
  }
}

void GunCon::ResetTransferState()
{
  m_transfer_state = TransferState::Idle;
}

bool GunCon::Transfer(const u8 data_in, u8* data_out)
{
  static constexpr u16 ID = 0x5A63;

  switch (m_transfer_state)
  {
    case TransferState::Idle:
    {
      *data_out = 0xFF;

      if (data_in == 0x01)
      {
        m_transfer_state = TransferState::Ready;
        return true;
      }
      return false;
    }

    case TransferState::Ready:
    {
      if (data_in == 0x42)
      {
        *data_out = Truncate8(ID);
        m_transfer_state = TransferState::IDMSB;
        return true;
      }

      *data_out = 0xFF;
      return false;
    }

    case TransferState::IDMSB:
    {
      *data_out = Truncate8(ID >> 8);
      m_transfer_state = TransferState::ButtonsLSB;
      return true;
    }

    case TransferState::ButtonsLSB:
    {
      *data_out = Truncate8(m_button_state);
      m_transfer_state = TransferState::ButtonsMSB;
      return true;
    }

    case TransferState::ButtonsMSB:
    {
      *data_out = Truncate8(m_button_state >> 8);
      m_transfer_state = TransferState::XLSB;
      return true;
    }

    case TransferState::XLSB:
    {
      UpdatePosition();
      *data_out = Truncate8(m_position_x);
      m_transfer_state = TransferState::XMSB;
      return true;
    }

    case TransferState::XMSB:
    {
      *data_out = Truncate8(m_position_x >> 8);
      m_transfer_state = TransferState::YLSB;
      return true;
    }

    case TransferState::YLSB:
    {
      *data_out = Truncate8(m_position_y);
      m_transfer_state = TransferState::YMSB;
      return true;
    }

    case TransferState::YMSB:
    {
      *data_out = Truncate8(m_position_y >> 8);
      m_transfer_state = TransferState::Idle;
      return false;
    }

    default:
      UnreachableCode();
  }
}

void GunCon::UpdatePosition()
{
  const auto& [window_x, window_y] = (m_has_relative_binds) ? GetAbsolutePositionFromRelativeAxes() :
                                                              InputManager::GetPointerAbsolutePosition(m_cursor_index);
  const GSVector2 display_pos = GPU::ConvertScreenCoordinatesToDisplayCoordinates(GSVector2(window_x, window_y));

  // are we within the active display area?
  u32 tick, line;
  s32 offset_tick, offset_line;
  if ((display_pos < GSVector2::zero()).anytrue() ||
      !GPU::ConvertDisplayCoordinatesToBeamTicksAndLines(display_pos, m_x_scale, &tick, &line) ||
      (offset_tick = static_cast<s32>(tick) + m_tick_offset) < 0 ||
      (offset_line = static_cast<s32>(line) + m_line_offset) < 0 || m_shoot_offscreen)
  {
    DEV_LOG("Lightgun out of range for window coordinates {:.0f},{:.0f}", window_x, window_y);
    m_position_x = 0x01;
    m_position_y = 0x0A;
    return;
  }

  // 8MHz units for X = 44100*768*11/7 = 53222400 / 8000000 = 6.6528
  const double divider = static_cast<double>(GPU::GetCRTCFrequency()) / 8000000.0;
  m_position_x = static_cast<u16>(static_cast<float>(offset_tick) / static_cast<float>(divider));
  m_position_y = static_cast<u16>(offset_line);
  DEV_LOG("Lightgun window coordinates {} -> tick {} line {} 8mhz ticks {}", display_pos, offset_tick, offset_line,
          m_position_x);
}

std::pair<float, float> GunCon::GetAbsolutePositionFromRelativeAxes() const
{
  const float screen_rel_x = (((m_relative_pos[1] > 0.0f) ? m_relative_pos[1] : -m_relative_pos[0]) + 1.0f) * 0.5f;
  const float screen_rel_y = (((m_relative_pos[3] > 0.0f) ? m_relative_pos[3] : -m_relative_pos[2]) + 1.0f) * 0.5f;
  const WindowInfo& wi = VideoThread::GetRenderWindowInfo();
  return std::make_pair(screen_rel_x * static_cast<float>(wi.surface_width),
                        screen_rel_y * static_cast<float>(wi.surface_height));
}

bool GunCon::CanUseSoftwareCursor() const
{
  return (InputManager::MAX_POINTER_DEVICES + m_index) < InputManager::MAX_SOFTWARE_CURSORS;
}

u32 GunCon::GetSoftwarePointerIndex() const
{
  return m_has_relative_binds ? (InputManager::MAX_POINTER_DEVICES + m_index) : m_cursor_index;
}

void GunCon::UpdateSoftwarePointerPosition()
{
  if (m_cursor_path.empty() || !CanUseSoftwareCursor())
    return;

  const auto& [window_x, window_y] = GetAbsolutePositionFromRelativeAxes();
  ImGuiManager::SetSoftwareCursorPosition(GetSoftwarePointerIndex(), window_x, window_y);
}

void GunCon::CloseGun4IRSerial()
{
#ifdef _WIN32
  if (m_gun4ir_serial_port != INVALID_HANDLE_VALUE)
  {
    SendGun4IRMessage("E");
    CloseHandle(m_gun4ir_serial_port);
    m_gun4ir_serial_port = INVALID_HANDLE_VALUE;
  }
#endif
}

bool GunCon::EnsureGun4IRSerial()
{
#ifdef _WIN32
  if (m_gun4ir_com_port == 0)
    return false;

  if (m_gun4ir_serial_port != INVALID_HANDLE_VALUE)
    return true;

  std::string serial_port_name = fmt::format("COM{}", m_gun4ir_com_port);
  if (m_gun4ir_com_port >= 10)
    serial_port_name = fmt::format("\\\\.\\COM{}", m_gun4ir_com_port);

  m_gun4ir_serial_port = CreateFileA(serial_port_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (m_gun4ir_serial_port == INVALID_HANDLE_VALUE)
  {
    WARNING_LOG("GunCon{} failed to open Gun4IR serial port {}", m_index + 1u, serial_port_name);
    return false;
  }

  DCB dcb_serial_params = {};
  dcb_serial_params.DCBlength = sizeof(dcb_serial_params);
  if (!GetCommState(m_gun4ir_serial_port, &dcb_serial_params))
  {
    CloseGun4IRSerial();
    return false;
  }

  dcb_serial_params.BaudRate = CBR_9600;
  dcb_serial_params.ByteSize = 8;
  dcb_serial_params.StopBits = ONESTOPBIT;
  dcb_serial_params.Parity = NOPARITY;
  if (!SetCommState(m_gun4ir_serial_port, &dcb_serial_params))
  {
    CloseGun4IRSerial();
    return false;
  }

  SendGun4IRMessage("S6");
  return true;
#else
  return false;
#endif
}

void GunCon::SendGun4IRMessage(const char* message)
{
#ifdef _WIN32
  if (m_gun4ir_serial_port == INVALID_HANDLE_VALUE)
    return;

  DWORD bytes_written;
  WriteFile(m_gun4ir_serial_port, message, static_cast<DWORD>(std::strlen(message)), &bytes_written, nullptr);
#endif
}

void GunCon::SendGun4IRRecoil()
{
  if (EnsureGun4IRSerial())
    SendGun4IRMessage("F0x2x0x");
}

std::unique_ptr<GunCon> GunCon::Create(u32 index)
{
  return std::make_unique<GunCon>(index);
}

static const Controller::ControllerBindingInfo s_binding_info[] = {
#define BUTTON(name, display_name, icon_name, binding, genb)                                                           \
  {name, display_name, icon_name, static_cast<u32>(binding), InputBindingInfo::Type::Button, genb}
#define HALFAXIS(name, display_name, icon_name, binding, genb)                                                         \
  {name, display_name, icon_name, static_cast<u32>(binding), InputBindingInfo::Type::HalfAxis, genb}

  // clang-format off
  {"Pointer", TRANSLATE_NOOP("GunCon", "Pointer/Aiming"), ICON_PF_MOUSE, static_cast<u32>(GunCon::Binding::ButtonCount), InputBindingInfo::Type::Pointer, GenericInputBinding::Unknown},
  BUTTON("Trigger", TRANSLATE_NOOP("GunCon", "Trigger"), ICON_PF_CROSS, GunCon::Binding::Trigger, GenericInputBinding::R2),
  BUTTON("ShootOffscreen", TRANSLATE_NOOP("GunCon", "Shoot Offscreen"), nullptr, GunCon::Binding::ShootOffscreen, GenericInputBinding::L2),
  BUTTON("A", TRANSLATE_NOOP("GunCon", "A"), ICON_PF_BUTTON_A, GunCon::Binding::A, GenericInputBinding::Cross),
  BUTTON("B", TRANSLATE_NOOP("GunCon", "B"), ICON_PF_BUTTON_B, GunCon::Binding::B, GenericInputBinding::Circle),
  BUTTON("Inventory", TRANSLATE_NOOP("GunCon", "Inventory Shortcut (A+B)"), ICON_PF_BUTTON_ALT_1, GunCon::Binding::Inventory, GenericInputBinding::Unknown),
  BUTTON("Options", TRANSLATE_NOOP("GunCon", "Options Shortcut (Trigger+A+B)"), ICON_PF_BUTTON_ALT_2, GunCon::Binding::Options, GenericInputBinding::Unknown),
  BUTTON("TriggerA", TRANSLATE_NOOP("GunCon", "Trigger+A Shortcut"), ICON_PF_BUTTON_ALT_1, GunCon::Binding::TriggerA, GenericInputBinding::Unknown),

  HALFAXIS("RelativeLeft", TRANSLATE_NOOP("GunCon", "Relative Left"), ICON_PF_ANALOG_LEFT, GunCon::Binding::RelativeLeft, GenericInputBinding::Unknown),
  HALFAXIS("RelativeRight", TRANSLATE_NOOP("GunCon", "Relative Right"), ICON_PF_ANALOG_RIGHT, GunCon::Binding::RelativeRight, GenericInputBinding::Unknown),
  HALFAXIS("RelativeUp", TRANSLATE_NOOP("GunCon", "Relative Up"), ICON_PF_ANALOG_UP, GunCon::Binding::RelativeUp, GenericInputBinding::Unknown),
  HALFAXIS("RelativeDown", TRANSLATE_NOOP("GunCon", "Relative Down"), ICON_PF_ANALOG_DOWN, GunCon::Binding::RelativeDown, GenericInputBinding::Unknown),
// clang-format on

#undef BUTTON
};

#ifndef __ANDROID__
static constexpr const char* DEFAULT_CROSSHAIR_PATH = "images" FS_OSPATH_SEPARATOR_STR "crosshair.png";
#else
static constexpr const char* DEFAULT_CROSSHAIR_PATH = "";
#endif

static const SettingInfo s_settings[] = {
  {SettingInfo::Type::Path, "CrosshairImagePath", TRANSLATE_NOOP("GunCon", "Crosshair Image Path"),
   TRANSLATE_NOOP("GunCon", "Path to an image to use as a crosshair/cursor."), DEFAULT_CROSSHAIR_PATH, nullptr, nullptr,
   nullptr, nullptr, nullptr, 0.0f},
  {SettingInfo::Type::Float, "CrosshairScale", TRANSLATE_NOOP("GunCon", "Crosshair Image Scale"),
   TRANSLATE_NOOP("GunCon", "Scale of crosshair image on screen."), "1", "0.0001", "100", "0.1", "%.0f%%", nullptr,
   100.0f},
  {SettingInfo::Type::String, "CrosshairColor", TRANSLATE_NOOP("GunCon", "Cursor Color"),
   TRANSLATE_NOOP("GunCon", "Applies a color to the chosen crosshair images, can be used for multiple players. Specify "
                            "in HTML/CSS format (e.g. #aabbcc)"),
   "#ffffff", nullptr, nullptr, nullptr, nullptr, nullptr, 0.0f},
  {SettingInfo::Type::Float, "XScale", TRANSLATE_NOOP("GunCon", "X Scale"),
   TRANSLATE_NOOP("GunCon", "Scales X coordinates relative to the center of the screen."), "1.0", "0.01", "2.0", "0.01",
   "%.0f%%", nullptr, 100.0f},
  {SettingInfo::Type::Integer, "PointerIndex", TRANSLATE_NOOP("GunCon", "Mouse Pointer Index"),
   TRANSLATE_NOOP("GunCon", "Selects which raw mouse pointer to use in mouse mode."),
   "0", "0", "7", "1", "%d", nullptr, 0.0f},
  {SettingInfo::Type::String, "PointerDevicePath", TRANSLATE_NOOP("GunCon", "Mouse HID Device Path"),
   TRANSLATE_NOOP("GunCon", "Optional raw mouse HID/device path, or a unique part of it. When this matches, it overrides Mouse Pointer Index."),
   "", nullptr, nullptr, nullptr, nullptr, nullptr, 0.0f},
  {SettingInfo::Type::Integer, "Gun4IRComPort", TRANSLATE_NOOP("GunCon", "Gun4IR COM Port"),
   TRANSLATE_NOOP("GunCon", "Serial COM port for direct Gun4IR recoil output. Set to 0 to disable."),
   "0", "0", "99", "1", "%d", nullptr, 0.0f},
  {SettingInfo::Type::Integer, "GunConLineOffset", TRANSLATE_NOOP("GunCon", "Line Offset"),
   TRANSLATE_NOOP("GunCon", "Offset applied to lightgun vertical position."), "0", "-128", "127", "1", "%u", nullptr,
   0.0f},
  {SettingInfo::Type::Integer, "GunConTickOffset", TRANSLATE_NOOP("GunCon", "Tick Offset"),
   TRANSLATE_NOOP("GunCon", "Offset applied to lightgun horizontal position."), "140", "-1000", "1000", "1", "%u",
   nullptr, 0.0f},
};

const Controller::ControllerInfo GunCon::INFO = {ControllerType::GunCon,
                                                 "GunCon",
                                                 TRANSLATE_NOOP("ControllerType", "GunCon"),
                                                 ICON_PF_LIGHT_GUN,
                                                 "images/controllers/guncon.svg",
                                                 s_binding_info,
                                                 s_settings};

void GunCon::LoadSettings(const SettingsInterface& si, const char* section, bool initial)
{
  Controller::LoadSettings(si, section, initial);

  m_x_scale = si.GetFloatValue(section, "XScale", 1.0f);

  std::string cursor_path = si.GetStringValue(section, "CrosshairImagePath", DEFAULT_CROSSHAIR_PATH);
  const float cursor_scale = si.GetFloatValue(section, "CrosshairScale", 1.0f);
  u32 cursor_color = 0xFFFFFF;
  if (std::string cursor_color_str = si.GetStringValue(section, "CrosshairColor", ""); !cursor_color_str.empty())
  {
    // Strip the leading hash, if it's a CSS style colour.
    const std::optional<u32> cursor_color_opt(StringUtil::FromChars<u32>(
      cursor_color_str[0] == '#' ? std::string_view(cursor_color_str).substr(1) : std::string_view(cursor_color_str),
      16));
    if (cursor_color_opt.has_value())
    {
      cursor_color = cursor_color_opt.value();
      cursor_color = (cursor_color & 0x00FF00u) | ((cursor_color >> 16) & 0xFFu) | ((cursor_color & 0xFFu) << 16);
    }
  }

  const s32 prev_pointer_index = GetSoftwarePointerIndex();

  m_has_relative_binds = (si.ContainsValue(section, "RelativeLeft") || si.ContainsValue(section, "RelativeRight") ||
                          si.ContainsValue(section, "RelativeUp") || si.ContainsValue(section, "RelativeDown"));
  const std::optional<u32> pointer_binding_index =
    InputManager::GetIndexFromPointerBinding(si.GetStringValue(section, "Pointer"));
  const u32 fallback_pointer_index =
    std::min<u32>(pointer_binding_index.value_or(m_index), InputManager::MAX_POINTER_DEVICES - 1u);
  u32 cursor_index =
    std::min<u32>(si.GetUIntValue(section, "PointerIndex", fallback_pointer_index), InputManager::MAX_POINTER_DEVICES - 1u);

  m_pointer_device_path = si.GetStringValue(section, "PointerDevicePath");
  if (!m_pointer_device_path.empty())
  {
    if (const std::optional<u32> pointer_index = InputManager::FindPointerDeviceByPath(m_pointer_device_path);
        pointer_index.has_value())
    {
      cursor_index = pointer_index.value();
      INFO_LOG("GunCon{} matched PointerDevicePath to {}: {}", m_index + 1u,
               InputManager::GetPointerDeviceName(cursor_index), InputManager::GetPointerDevicePath(cursor_index));
    }
    else
    {
      WARNING_LOG("GunCon{} PointerDevicePath did not match a unique raw mouse, falling back to {}: {}", m_index + 1u,
                  InputManager::GetPointerDeviceName(cursor_index), m_pointer_device_path);
    }
  }

  const u32 gun4ir_com_port = si.GetUIntValue(section, "Gun4IRComPort", 0);
  if (m_gun4ir_com_port != gun4ir_com_port)
  {
    CloseGun4IRSerial();
    m_gun4ir_com_port = gun4ir_com_port;
  }

  m_cursor_index = static_cast<u8>(cursor_index);

  const s32 new_pointer_index = GetSoftwarePointerIndex();

  if (prev_pointer_index != new_pointer_index || m_cursor_path != cursor_path || m_cursor_scale != cursor_scale ||
      m_cursor_color != cursor_color)
  {
    if (!initial && prev_pointer_index != new_pointer_index &&
        static_cast<u32>(prev_pointer_index) < InputManager::MAX_SOFTWARE_CURSORS)
    {
      ImGuiManager::ClearSoftwareCursor(prev_pointer_index);
    }

    // Pointer changed, so need to update software cursor.
    const bool had_software_cursor = !m_cursor_path.empty();
    m_cursor_path = std::move(cursor_path);
    m_cursor_scale = cursor_scale;
    m_cursor_color = cursor_color;
    if (static_cast<u32>(new_pointer_index) < InputManager::MAX_SOFTWARE_CURSORS)
    {
      if (!m_cursor_path.empty())
      {
        std::string image_path;
#ifndef __ANDROID__
        if (!Path::IsAbsolute(m_cursor_path))
          image_path = Path::Combine(EmuFolders::Resources, m_cursor_path);
        else
          image_path = m_cursor_path;
#else
        image_path = m_cursor_path;
#endif

        ImGuiManager::SetSoftwareCursor(new_pointer_index, std::move(image_path), m_cursor_scale, m_cursor_color);
        if (m_has_relative_binds)
          UpdateSoftwarePointerPosition();
      }
      else if (had_software_cursor)
      {
        ImGuiManager::ClearSoftwareCursor(new_pointer_index);
      }
    }
  }

  // NOTE: Settings are prefixed to avoid conflicting with Justifier, since stupid me in 2020 thought it was a good idea
  // to have all controllers sharing the same configuration section.
  m_line_offset = static_cast<s8>(std::clamp<int>(si.GetIntValue(section, "GunConLineOffset", DEFAULT_LINE_OFFSET),
                                                  std::numeric_limits<s8>::min(), std::numeric_limits<s8>::max()));
  m_tick_offset = static_cast<s16>(std::clamp<int>(si.GetIntValue(section, "GunConTickOffset", DEFAULT_TICK_OFFSET),
                                                   std::numeric_limits<s16>::min(), std::numeric_limits<s16>::max()));
}
