#pragma once

#include <string_view>

namespace cowboy::game {

enum class PlayerState { kLobby, kMatching, kRoomWaiting, kPlaying, kFinished };

inline std::string_view player_state_name(PlayerState state) {
  switch (state) {
    case PlayerState::kLobby: return "LOBBY";
    case PlayerState::kMatching: return "MATCHING";
    case PlayerState::kRoomWaiting: return "ROOM_WAITING";
    case PlayerState::kPlaying: return "PLAYING";
    case PlayerState::kFinished: return "FINISHED";
  }
  return "LOBBY";
}

}  // namespace cowboy::game
