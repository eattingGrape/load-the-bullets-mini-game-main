#include "game/RoomManager.h"

#include <iomanip>
#include <random>
#include <sstream>

namespace cowboy::game {

RoomManager::RoomManager() : rng_(std::random_device{}()) {}

std::string RoomManager::next_code() {
  for (int attempt = 0; attempt < 20000; ++attempt) {
    std::ostringstream code;
    code << std::setw(4) << std::setfill('0')
         << std::uniform_int_distribution<int>(0, 9999)(rng_);
    if (by_code_.count(code.str()) == 0) return code.str();
  }
  return {};
}

void RoomManager::add(const Room::Ptr& room) {
  rooms_.insert(room);
  if (!room->code().empty()) by_code_[room->code()] = room;
}

Room::Ptr RoomManager::find(const std::string& code) const {
  const auto found = by_code_.find(code);
  return found == by_code_.end() ? nullptr : found->second;
}

void RoomManager::remove(const Room::Ptr& room) {
  rooms_.erase(room);
  if (!room->code().empty()) by_code_.erase(room->code());
}

std::vector<Room::Ptr> RoomManager::all() const {
  return {rooms_.begin(), rooms_.end()};
}

bool valid_room_code(const std::string& code) {
  if (code.size() != 4) return false;
  for (unsigned char c : code) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

}  // namespace cowboy::game
