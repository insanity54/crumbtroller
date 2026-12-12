#include "serial.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {

#ifdef _WIN32
std::string winError(const char *what, DWORD code) {
  return std::string(what) + " (Win32 error " + std::to_string(code) + ")";
}
#endif

}  // namespace

SerialPort::~SerialPort() { close(); }

bool SerialPort::isOpen() const {
#ifdef _WIN32
  return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
#else
  return fd_ >= 0;
#endif
}

bool SerialPort::open(const std::string &path, std::string &error) {
  close();
  path_ = path;
  error.clear();
  if (path.empty()) {
    error = "No serial port selected";
    return false;
  }

#ifdef _WIN32
  std::string device = path;
  if (device.rfind("\\\\.\\", 0) != 0) device = "\\\\.\\" + device;
  HANDLE h = CreateFileA(device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    error = winError(("Cannot open " + path).c_str(), GetLastError());
    return false;
  }

  DCB dcb{};
  dcb.DCBlength = sizeof(dcb);
  if (!GetCommState(h, &dcb)) {
    error = winError("GetCommState failed", GetLastError());
    CloseHandle(h);
    return false;
  }
  dcb.BaudRate = CBR_115200;
  dcb.ByteSize = 8;
  dcb.Parity = NOPARITY;
  dcb.StopBits = ONESTOPBIT;
  dcb.fBinary = TRUE;
  dcb.fParity = FALSE;
  dcb.fOutxCtsFlow = FALSE;
  dcb.fOutxDsrFlow = FALSE;
  dcb.fDtrControl = DTR_CONTROL_DISABLE;
  dcb.fRtsControl = RTS_CONTROL_DISABLE;
  dcb.fOutX = FALSE;
  dcb.fInX = FALSE;
  if (!SetCommState(h, &dcb)) {
    error = winError("SetCommState failed", GetLastError());
    CloseHandle(h);
    return false;
  }

  COMMTIMEOUTS timeouts{};
  timeouts.ReadIntervalTimeout = MAXDWORD;
  timeouts.ReadTotalTimeoutMultiplier = 0;
  timeouts.ReadTotalTimeoutConstant = 0;
  timeouts.WriteTotalTimeoutMultiplier = 0;
  timeouts.WriteTotalTimeoutConstant = 100;
  SetCommTimeouts(h, &timeouts);
  SetupComm(h, 4096, 4096);
  PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
  handle_ = h;
#else
  int fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    error = "Cannot open " + path + ": " + std::strerror(errno);
    return false;
  }

  termios tio{};
  if (tcgetattr(fd, &tio) != 0) {
    error = "tcgetattr failed: " + std::string(std::strerror(errno));
    ::close(fd);
    return false;
  }
  cfmakeraw(&tio);
  tio.c_cflag |= (CLOCAL | CREAD);
  tio.c_cflag &= ~(PARENB | CSTOPB | CRTSCTS);
  tio.c_cflag &= ~CSIZE;
  tio.c_cflag |= CS8;
  tio.c_cc[VMIN] = 0;
  tio.c_cc[VTIME] = 0;
  cfsetispeed(&tio, B115200);
  cfsetospeed(&tio, B115200);
  if (tcsetattr(fd, TCSANOW, &tio) != 0) {
    error = "tcsetattr failed: " + std::string(std::strerror(errno));
    ::close(fd);
    return false;
  }
  tcflush(fd, TCIOFLUSH);
  fd_ = fd;
#endif
  rx_.clear();
  return true;
}

void SerialPort::close() {
#ifdef _WIN32
  if (handle_ && handle_ != INVALID_HANDLE_VALUE) CloseHandle(static_cast<HANDLE>(handle_));
  handle_ = nullptr;
#else
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
#endif
  rx_.clear();
}

bool SerialPort::writeLine(const std::string &line) {
  if (!isOpen()) return false;
  std::string data = line;
  data.push_back('\n');

#ifdef _WIN32
  size_t off = 0;
  while (off < data.size()) {
    DWORD wrote = 0;
    if (!WriteFile(static_cast<HANDLE>(handle_), data.data() + off,
                   static_cast<DWORD>(data.size() - off), &wrote, nullptr)) {
      return false;
    }
    if (wrote == 0) return false;
    off += wrote;
  }
  return true;
#else
  size_t off = 0;
  while (off < data.size()) {
    ssize_t n = ::write(fd_, data.data() + off, data.size() - off);
    if (n > 0) {
      off += static_cast<size_t>(n);
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      pollfd pfd{fd_, POLLOUT, 0};
      if (::poll(&pfd, 1, 100) > 0) continue;
    }
    return false;
  }
  return true;
#endif
}

void SerialPort::drain() {
  if (!isOpen()) return;
  char buf[512];
#ifdef _WIN32
  COMSTAT stat{};
  DWORD errors = 0;
  if (!ClearCommError(static_cast<HANDLE>(handle_), &errors, &stat)) return;
  DWORD avail = stat.cbInQue;
  if (avail == 0) return;
  DWORD want = (std::min)<DWORD>(avail, static_cast<DWORD>(sizeof(buf)));
  DWORD got = 0;
  if (ReadFile(static_cast<HANDLE>(handle_), buf, want, &got, nullptr)) {
    rx_.append(buf, got);
  }
#else
  for (;;) {
    ssize_t n = ::read(fd_, buf, sizeof(buf));
    if (n > 0) {
      rx_.append(buf, static_cast<size_t>(n));
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
    if (n == 0) break;
    close();
    break;
  }
#endif
  if (rx_.size() > 8192) rx_.erase(0, rx_.size() - 4096);
}

bool SerialPort::readLine(std::string &line) {
  drain();
  size_t nl = rx_.find('\n');
  if (nl == std::string::npos) return false;
  line = rx_.substr(0, nl);
  rx_.erase(0, nl + 1);
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return true;
}

std::vector<std::string> listSerialPorts() {
  std::vector<std::string> out;
#ifdef _WIN32
  for (int i = 1; i <= 32; i++) out.push_back("COM" + std::to_string(i));
#else
  const char *patterns[] = {
#ifdef __APPLE__
      "/dev/cu.usbmodem*", "/dev/cu.usbserial*", "/dev/tty.usbmodem*", "/dev/tty.usbserial*",
#else
      "/dev/ttyACM*", "/dev/ttyUSB*", "/dev/serial/by-id/*",
#endif
  };
  for (const char *pattern : patterns) {
    glob_t g{};
    if (glob(pattern, 0, nullptr, &g) == 0) {
      for (size_t i = 0; i < g.gl_pathc; i++) out.emplace_back(g.gl_pathv[i]);
    }
    globfree(&g);
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
#endif
  return out;
}
