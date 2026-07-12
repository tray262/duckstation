// SPDX-FileCopyrightText: 2026
// SPDX-License-Identifier: CC-BY-NC-ND-4.0

#pragma once

#include "common/types.h"

#include <string>

#ifdef _WIN32
#include "common/windows_headers.h"
#endif

class MameHookerProxy
{
public:
  static MameHookerProxy& GetInstance();

  void Init();
  void CloseGame();
  void Gunshot(u32 gun_index);
  void SendState(const std::string& key, int value);
  void StartGame(const std::string& id);

private:
#ifdef _WIN32
  static bool FileExists(const wchar_t* file_path);
  static std::string GetExecutableDirectory();

  void ClosePipe(HANDLE& pipe);
  void ResetPipes();
  bool EnsureRecoilPipe(u32 gun_index);

  std::string m_active_game;
  HANDLE m_control_pipe = nullptr;
  HANDLE m_recoil_pipes[4] = {};
  bool m_control_pipe_connected = false;
  bool m_recoil_pipe_connected[4] = {};
  bool m_active = false;
  PROCESS_INFORMATION* m_process_info = nullptr;
#endif
};
