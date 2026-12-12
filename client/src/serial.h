#pragma once

#include <string>
#include <vector>

class SerialPort {
 public:
  SerialPort() = default;
  ~SerialPort();

  SerialPort(const SerialPort &) = delete;
  SerialPort &operator=(const SerialPort &) = delete;

  bool open(const std::string &path, std::string &error);
  void close();
  bool isOpen() const;
  const std::string &path() const { return path_; }

  bool writeLine(const std::string &line);
  // Reads one complete newline-terminated line if available.
  bool readLine(std::string &line);

 private:
  void drain();
  std::string path_;
  std::string rx_;
#ifdef _WIN32
  void *handle_ = nullptr;
#else
  int fd_ = -1;
#endif
};

std::vector<std::string> listSerialPorts();
