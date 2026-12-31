// Command-line front end: one command per line in, one JSON reply per line out.
#include <iostream>
#include <string>
#include <thread>
#include "session.h"
int main() {
  pd::Session s;
  unsigned hc = std::thread::hardware_concurrency();
  s.command("params threads=" + std::to_string(hc ? hc : 1));
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line == "quit" || line == "exit") break;
    if (line.empty()) continue;
    std::cout << s.command(line) << std::endl;
  }
}
