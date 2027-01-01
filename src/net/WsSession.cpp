#include "net/WsSession.h"

#include <boost/asio/bind_executor.hpp>
#include <boost/asio/buffer.hpp>
#include <boost/asio/buffers_iterator.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core/bind_handler.hpp>

#include <exception>
#include <utility>

#include "protocol/Json.h"
#include "util/Log.h"

namespace cowboy::net {
namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto kPingInterval = 5s;
constexpr auto kPongTimeout = 10s;

std::string take_text(beast::flat_buffer& buffer) {
  const auto data = buffer.data();
  std::string out;
  out.reserve(buffer.size());
  for (auto it = asio::buffers_begin(data); it != asio::buffers_end(data); ++it) {
    out.push_back(static_cast<char>(*it));
  }
  buffer.consume(buffer.size());
  return out;
}

// 这些错误说明对端发来的是普通 HTTP 请求，而不是 WebSocket 升级请求。
bool is_plain_http_request(const boost::system::error_code& ec) {
  return ec == beast::websocket::error::no_connection ||
         ec == beast::websocket::error::no_connection_upgrade ||
         ec == beast::websocket::error::no_upgrade ||
         ec == beast::websocket::error::no_upgrade_websocket ||
         ec == beast::websocket::error::bad_method ||
         ec == beast::websocket::error::bad_http_version ||
         ec == beast::websocket::error::no_host;
}

}  // namespace

std::atomic<std::uint64_t> WsSession::next_id_{0};

WsSession::WsSession(boost::asio::io_context& ioc, boost::asio::ip::tcp::socket socket,
                     std::size_t max_message_bytes)
    : strand_(asio::make_strand(ioc)),
      ws_(beast::tcp_stream(std::move(socket))),
      heartbeat_timer_(strand_),
      last_pong_(Clock::now()),
      max_message_bytes_(max_message_bytes),
      id_(++next_id_) {}

void WsSession::start(MessageHandler handler, CloseHandler close_handler) {
  handler_ = std::move(handler);
  close_handler_ = std::move(close_handler);
  asio::post(strand_, [self = shared_from_this()]() {
    self->ws_.set_option(
        beast::websocket::stream_base::timeout::suggested(beast::role_type::server));
    self->ws_.async_accept(asio::bind_executor(
        self->strand_, beast::bind_front_handler(&WsSession::on_accept, self)));
  });
}

void WsSession::on_accept(boost::system::error_code ec) {
  if (ec) {
    if (is_plain_http_request(ec)) {
      // 用浏览器直接打开 8888 会走到这里，给出可操作的提示而不是笼统的握手失败。
      log_info("8888 收到普通 HTTP 请求：游戏页面在 http://<服务器IP>:8080，8888 仅供 WebSocket 使用");
      teardown("PLAIN_HTTP_ON_WS_PORT");
      return;
    }
    if (!closed_) log_warn("WebSocket 握手失败: " + ec.message());
    teardown("HANDSHAKE_FAILED");
    return;
  }
  open_.store(true);
  ws_.read_message_max(max_message_bytes_);
  ws_.text(true);
  last_pong_ = Clock::now();
  ws_.control_callback(
      [weak = weak_from_this()](beast::websocket::frame_type kind,
                                boost::string_view) {
        if (kind != beast::websocket::frame_type::pong) return;
        if (auto self = weak.lock()) self->last_pong_ = Clock::now();
      });
  send(R"({"type":"HELLO","server":"cowboy","protocol":1})");
  schedule_ping();
  do_read();
}

void WsSession::do_read() {
  buffer_.consume(buffer_.size());
  ws_.async_read(buffer_, asio::bind_executor(
                              strand_, beast::bind_front_handler(&WsSession::on_read,
                                                                 shared_from_this())));
}

void WsSession::on_read(boost::system::error_code ec, std::size_t bytes) {
  (void)bytes;
  if (ec) {
    std::string reason = "READ_ERROR";
    if (ec == beast::websocket::error::closed || ec == asio::error::eof ||
        ec == asio::error::connection_reset) {
      reason = "PEER_CLOSED";
    } else if (ec == beast::websocket::error::message_too_big) {
      reason = "MESSAGE_TOO_BIG";
    } else if (ec != asio::error::operation_aborted) {
      log_debug("WebSocket 读结束: " + ec.message());
    }
    teardown(reason);
    return;
  }
  if (!ws_.got_text()) {
    buffer_.consume(buffer_.size());
    send(protocol::error_frame("TEXT_ONLY", "仅支持 WebSocket 文本帧"));
    do_read();
    return;
  }

  std::string text = take_text(buffer_);
  if (handler_) {
    try {
      handler_(*this, std::move(text));
    } catch (const std::exception& ex) {
      log_error(std::string("消息处理异常: ") + ex.what());
      send(protocol::error_frame("INTERNAL_ERROR", "消息处理失败"));
    } catch (...) {
      log_error("消息处理出现未知异常");
      send(protocol::error_frame("INTERNAL_ERROR", "消息处理失败"));
    }
  }
  if (open_.load()) do_read();
}

void WsSession::send(std::string text) {
  asio::post(strand_, [self = shared_from_this(), text = std::move(text)]() mutable {
    if (self->closed_) return;
    self->outbox_.push_back(std::move(text));
    if (!self->writing_) self->do_write();
  });
}

void WsSession::do_write() {
  if (outbox_.empty() || closed_) {
    writing_ = false;
    return;
  }
  writing_ = true;
  ws_.async_write(asio::buffer(outbox_.front()),
                  asio::bind_executor(
                      strand_, beast::bind_front_handler(&WsSession::on_write,
                                                         shared_from_this())));
}

void WsSession::on_write(boost::system::error_code ec, std::size_t bytes) {
  (void)bytes;
  if (ec) {
    if (ec != asio::error::operation_aborted) teardown("WRITE_ERROR");
    return;
  }
  outbox_.pop_front();
  do_write();
}

void WsSession::schedule_ping() {
  heartbeat_timer_.expires_after(kPingInterval);
  heartbeat_timer_.async_wait(asio::bind_executor(
      strand_, [weak = weak_from_this()](boost::system::error_code ec) {
        if (auto self = weak.lock()) self->on_ping_timer(ec);
      }));
}

void WsSession::on_ping_timer(boost::system::error_code ec) {
  if (ec || closed_) return;
  if (Clock::now() - last_pong_ >= kPongTimeout) {
    teardown("HEARTBEAT_TIMEOUT");
    return;
  }
  ws_.async_ping({}, asio::bind_executor(
                         strand_, beast::bind_front_handler(&WsSession::on_ping_sent,
                                                            shared_from_this())));
}

void WsSession::on_ping_sent(boost::system::error_code ec) {
  if (closed_) return;
  if (ec) {
    if (ec != asio::error::operation_aborted) teardown("PING_FAILED");
    return;
  }
  schedule_ping();
}

void WsSession::close(std::string reason) {
  asio::post(strand_, [self = shared_from_this(), reason = std::move(reason)]() {
    self->teardown(reason);
  });
}

void WsSession::teardown(const std::string& reason) {
  if (closed_) return;
  closed_ = true;
  open_.store(false);
  heartbeat_timer_.cancel();
  outbox_.clear();
  writing_ = false;
  ws_.control_callback({});
  beast::error_code ec;
  ws_.next_layer().socket().cancel(ec);
  ws_.next_layer().socket().shutdown(asio::ip::tcp::socket::shutdown_both, ec);
  ws_.next_layer().socket().close(ec);
  pid_.store(0);
  handler_ = {};
  if (close_handler_) {
    auto handler = std::move(close_handler_);
    close_handler_ = {};
    handler(shared_from_this(), reason);
  }
}

}  // namespace cowboy::net
