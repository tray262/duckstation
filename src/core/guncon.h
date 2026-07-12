// SPDX-FileCopyrightText: 2019-2024 Connor McLaughlin <stenzek@gmail.com>
// SPDX-License-Identifier: CC-BY-NC-ND-4.0

#pragma once

#include "controller.h"

#ifdef _WIN32
#include "common/windows_headers.h"
#endif

#include <memory>
#include <string>

class GunCon final : public Controller
{
public:
  enum class Binding : u8
  {
    Trigger = 0,
    A = 1,
    B = 2,
    ShootOffscreen = 3,
    ButtonCount = 4,

    Inventory = 4,
    Options = 5,
    TriggerA = 6,

    RelativeLeft = 7,
    RelativeRight = 8,
    RelativeUp = 9,
    RelativeDown = 10,
    BindingCount = 11,
  };

  static const Controller::ControllerInfo INFO;

  explicit GunCon(u32 index);
  ~GunCon() override;

  static std::unique_ptr<GunCon> Create(u32 index);

  ControllerType GetType() const override;

  void Reset() override;
  bool DoState(StateWrapper& sw, bool apply_input_state) override;

  void LoadSettings(const SettingsInterface& si, const char* section, bool initial) override;

  float GetBindState(u32 index) const override;
  void SetBindState(u32 index, float value) override;

  void ResetTransferState() override;
  bool Transfer(const u8 data_in, u8* data_out) override;

private:
  enum class TransferState : u8
  {
    Idle,
    Ready,
    IDMSB,
    ButtonsLSB,
    ButtonsMSB,
    XLSB,
    XMSB,
    YLSB,
    YMSB
  };

  static constexpr s8 DEFAULT_LINE_OFFSET = 0;
  static constexpr s16 DEFAULT_TICK_OFFSET = -140;

  void UpdatePosition();

  // 0..1, not -1..1.
  std::pair<float, float> GetAbsolutePositionFromRelativeAxes() const;
  bool CanUseSoftwareCursor() const;
  u32 GetSoftwarePointerIndex() const;
  void UpdateSoftwarePointerPosition();
  void CloseGun4IRSerial();
  bool EnsureGun4IRSerial();
  void SendGun4IRMessage(const char* message);
  void SendGun4IRRecoil();

  s16 m_tick_offset = DEFAULT_TICK_OFFSET;
  s8 m_line_offset = DEFAULT_LINE_OFFSET;
  bool m_has_relative_binds = false;
  float m_x_scale = 1.0f;

  // buttons are active low
  u16 m_button_state = UINT16_C(0xFFFF);
  u16 m_position_x = 0;
  u16 m_position_y = 0;
  bool m_shoot_offscreen = false;

  TransferState m_transfer_state = TransferState::Idle;

  float m_relative_pos[4] = {};
  u8 m_cursor_index = 0;
  std::string m_pointer_device_path;
  u32 m_gun4ir_com_port = 0;

  float m_cursor_scale = 1.0f;
  u32 m_cursor_color = 0xFFFFFFFFu;
  std::string m_cursor_path;

#ifdef _WIN32
  HANDLE m_gun4ir_serial_port = INVALID_HANDLE_VALUE;
#endif
};
