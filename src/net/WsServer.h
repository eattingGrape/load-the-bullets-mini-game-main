#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/strand.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "net/WsSession.h"

namespace cowboy::net {

// 8888 WebSocket 接入层；保留活动会话以便信号退出时统一关闭。
class WsServer : public std::enable_shared_from_this<WsServer> {
 public:
  WsServer(boost::asio::io_context& ioc, std::string bind_address,
           unsigned short port, std::size_t max_message_bytes);

  void start();
  void stop();

  void set_message_handler(WsSession::MessageHandler handler);
  void set_close_handler(WsSession::CloseHandler handler);

 private:
  void do_accept();
  void remove_session(std::uint64_t id);

  using Strand = boost::asio::strand<boost::asio::io_context::executor_type>;
  boost::asio::io_context& ioc_;
  Strand strand_;
  boost::asio::ip::tcp::acceptor acceptor_;
  std::size_t max_message_bytes_;
  WsSession::MessageHandler handler_;
  WsSession::CloseHandler close_handler_;
  std::mutex sessions_mutex_;
  std::unordered_map<std::uint64_t, WsSession::Ptr> sessions_;
  std::atomic<bool> stopping_{false};
};

}  // namespace cowboy::net
