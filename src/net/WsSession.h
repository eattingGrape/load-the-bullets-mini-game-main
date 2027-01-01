#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/websocket/stream.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>

namespace cowboy::net {

// 单个 WebSocket 连接。socket、读写队列、心跳只在连接 strand 上访问。
class WsSession : public std::enable_shared_from_this<WsSession> {
 public:
  using Ptr = std::shared_ptr<WsSession>;
  using Strand = boost::asio::strand<boost::asio::io_context::executor_type>;
  using MessageHandler = std::function<void(WsSession&, std::string)>;
  using CloseHandler = std::function<void(Ptr, std::string)>;

  WsSession(boost::asio::io_context& ioc, boost::asio::ip::tcp::socket socket,
            std::size_t max_message_bytes);

  void start(MessageHandler handler, CloseHandler close_handler = {});
  void send(std::string text);
  void close(std::string reason = "SERVER_CLOSE");

  Strand get_strand() const { return strand_; }
  std::uint64_t id() const { return id_; }
  bool is_open() const { return open_.load(); }
  bool authenticated() const { return pid_.load() > 0; }
  std::int64_t pid() const { return pid_.load(); }
  void set_authenticated(std::int64_t pid) { pid_.store(pid); }
  void clear_authentication() { pid_.store(0); }

 private:
  void on_accept(boost::system::error_code ec);
  void do_read();
  void on_read(boost::system::error_code ec, std::size_t bytes);
  void do_write();
  void on_write(boost::system::error_code ec, std::size_t bytes);
  void schedule_ping();
  void on_ping_timer(boost::system::error_code ec);
  void on_ping_sent(boost::system::error_code ec);
  void teardown(const std::string& reason);

  static std::atomic<std::uint64_t> next_id_;

  Strand strand_;
  boost::beast::websocket::stream<boost::beast::tcp_stream> ws_;
  boost::beast::flat_buffer buffer_;
  boost::asio::steady_timer heartbeat_timer_;
  std::chrono::steady_clock::time_point last_pong_;
  std::deque<std::string> outbox_;
  MessageHandler handler_;
  CloseHandler close_handler_;
  std::size_t max_message_bytes_;
  std::uint64_t id_;
  std::atomic<std::int64_t> pid_{0};
  std::atomic<bool> open_{false};
  bool writing_{false};
  bool closed_{false};
};

}  // namespace cowboy::net
