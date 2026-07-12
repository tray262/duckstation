// SPDX-FileCopyrightText: 2026
// SPDX-License-Identifier: CC-BY-NC-ND-4.0

#include "mame_hooker_proxy.h"

#include "common/log.h"

#include <chrono>
#include <iterator>
#include <thread>

LOG_CHANNEL(MameHooker);

MameHookerProxy& MameHookerProxy::GetInstance()
{
  static MameHookerProxy s_instance;
  return s_instance;
}

#ifdef _WIN32

bool MameHookerProxy::FileExists(const wchar_t* file_path)
{
  const DWORD file_attributes = GetFileAttributesW(file_path);
  return (file_attributes != INVALID_FILE_ATTRIBUTES && !(file_attributes & FILE_ATTRIBUTE_DIRECTORY));
}

std::string MameHookerProxy::GetExecutableDirectory()
{
  char buffer[MAX_PATH];
  const DWORD length = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
  if (length == 0 || length == MAX_PATH)
    return {};

  std::string full_path(buffer, length);
  const size_t slash_pos = full_path.find_last_of("\\/");
  return (slash_pos == std::string::npos) ? std::string() : full_path.substr(0, slash_pos);
}

void MameHookerProxy::ClosePipe(HANDLE& pipe)
{
  if (pipe && pipe != INVALID_HANDLE_VALUE)
    CloseHandle(pipe);

  pipe = nullptr;
}

void MameHookerProxy::ResetPipes()
{
  ClosePipe(m_control_pipe);
  for (HANDLE& pipe : m_recoil_pipes)
    ClosePipe(pipe);

  m_control_pipe_connected = false;
  for (bool& connected : m_recoil_pipe_connected)
    connected = false;
}

bool MameHookerProxy::EnsureRecoilPipe(u32 gun_index)
{
  static constexpr const char* PIPE_NAMES[] = {
    "\\\\.\\pipe\\MameHookerProxyRecoilGunA",
    "\\\\.\\pipe\\MameHookerProxyRecoilGunB",
    "\\\\.\\pipe\\MameHookerProxyRecoilGunC",
    "\\\\.\\pipe\\MameHookerProxyRecoilGunD",
  };

  if (gun_index >= std::size(PIPE_NAMES))
    return false;

  if (m_recoil_pipe_connected[gun_index])
    return true;

  ClosePipe(m_recoil_pipes[gun_index]);
  m_recoil_pipes[gun_index] =
    CreateFileA(PIPE_NAMES[gun_index], GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  m_recoil_pipe_connected[gun_index] = (m_recoil_pipes[gun_index] != INVALID_HANDLE_VALUE);
  if (!m_recoil_pipe_connected[gun_index])
    m_recoil_pipes[gun_index] = nullptr;

  return m_recoil_pipe_connected[gun_index];
}

#endif

void MameHookerProxy::Init()
{
#ifdef _WIN32
  m_control_pipe_connected = false;
  m_process_info = nullptr;
#endif
}

void MameHookerProxy::CloseGame()
{
#ifdef _WIN32
  m_active_game.clear();
  m_active = false;

  bool need_force_close = true;
  if (m_process_info)
  {
    if (m_control_pipe_connected)
    {
      static constexpr const char CLOSE_MESSAGE[] = "CLOSE";
      DWORD bytes_written;
      if (WriteFile(m_control_pipe, CLOSE_MESSAGE, sizeof(CLOSE_MESSAGE) - 1, &bytes_written, nullptr))
        need_force_close = false;
    }

    if (need_force_close)
    {
      DWORD exit_code;
      if (GetExitCodeProcess(m_process_info->hProcess, &exit_code) && exit_code == STILL_ACTIVE)
        TerminateProcess(m_process_info->hProcess, 0);
    }

    CloseHandle(m_process_info->hProcess);
    CloseHandle(m_process_info->hThread);
    delete m_process_info;
    m_process_info = nullptr;
  }

  ResetPipes();
#endif
}

void MameHookerProxy::Gunshot(u32 gun_index)
{
#ifdef _WIN32
  if (!m_control_pipe_connected || !m_active || !EnsureRecoilPipe(gun_index))
    return;

  static constexpr const char MESSAGE[] = "1";
  DWORD bytes_written;
  if (!WriteFile(m_recoil_pipes[gun_index], MESSAGE, sizeof(MESSAGE) - 1, &bytes_written, nullptr))
  {
    ClosePipe(m_recoil_pipes[gun_index]);
    m_recoil_pipe_connected[gun_index] = false;
  }
#endif
}

void MameHookerProxy::SendState(const std::string& key, int value)
{
#ifdef _WIN32
  if (!m_control_pipe_connected || !m_active)
    return;

  const std::string message = key + ":" + std::to_string(value);
  DWORD bytes_written;
  if (WriteFile(m_control_pipe, message.c_str(), static_cast<DWORD>(message.length()), &bytes_written, nullptr))
    return;

  ClosePipe(m_control_pipe);
  m_control_pipe = CreateFileA("\\\\.\\pipe\\MameHookerProxyControl", GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0,
                               nullptr);
  m_control_pipe_connected = (m_control_pipe != INVALID_HANDLE_VALUE);
  if (!m_control_pipe_connected)
    m_control_pipe = nullptr;
#endif
}

void MameHookerProxy::StartGame(const std::string& id)
{
#ifdef _WIN32
  if (id.empty() || id == m_active_game)
    return;

  CloseGame();

  m_active_game = id;
  m_active = true;

  const std::string executable_directory = GetExecutableDirectory();
  if (executable_directory.empty())
    return;

  const std::string program_path = executable_directory + "\\MameOutputSender.exe";
  const std::string command_line =
    program_path + " gamename=\"" + id + "\" outputs=\"GunRecoil_P1,GunRecoil_P2,TriggerPress_P1,TriggerPress_P2\"";

  std::wstring wide_program_path(program_path.begin(), program_path.end());
  if (!FileExists(wide_program_path.c_str()))
  {
    WARNING_LOG("MameOutputSender.exe was not found next to the DuckStation executable.");
    return;
  }

  m_process_info = new PROCESS_INFORMATION();
  STARTUPINFOA startup_info = {};
  startup_info.cb = sizeof(startup_info);

  std::string mutable_command_line = command_line;
  if (!CreateProcessA(nullptr, mutable_command_line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup_info,
                      m_process_info))
  {
    ERROR_LOG("Failed to launch MameOutputSender.exe: {}", GetLastError());
    delete m_process_info;
    m_process_info = nullptr;
    return;
  }

  std::thread([this]() {
    for (int attempt = 0; m_active && attempt < 50; attempt++)
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      m_control_pipe =
        CreateFileA("\\\\.\\pipe\\MameHookerProxyControl", GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
      if (m_control_pipe != INVALID_HANDLE_VALUE)
      {
        m_control_pipe_connected = true;
        return;
      }

      m_control_pipe = nullptr;
      m_control_pipe_connected = false;
    }
  }).detach();
#endif
}
