#pragma once

#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "game/Room.h"

namespace cowboy::game {

// 仅在 Application strand 上使用，因此房间表无需额外互斥锁。
class RoomManager {
 public:
  RoomManager();

  std::string next_code();
  void add(const Room::Ptr& room);
  Room::Ptr find(const std::string& code) const;
  void remove(const Room::Ptr& room);
  std::vector<Room::Ptr> all() const;
  std::size_t size() const { return rooms_.size(); }

 private:
  std::unordered_map<std::string, Room::Ptr> by_code_;
  std::unordered_set<Room::Ptr> rooms_;
  std::mt19937 rng_;
};

bool valid_room_code(const std::string& code);

}  // namespace cowboy::game
