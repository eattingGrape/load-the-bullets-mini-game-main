#include "net/WsServer.h"

#include <boost/asio/bind_executor.hpp>
#include <boost/asio/post.hpp>
#include <boost/beast/core.hpp>

#include <stdexcept>
#include <utility>
#include <vector>

#include "util/Log.h"

namespace cowboy::net {
namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
using tcp = asio::ip::tcp;

}  // namespace

WsServer::WsServer(boost::asio::io_context& ioc, std::string bind_address,
                   unsigned short port, std::size_t max_message_bytes)
    : ioc_(ioc),
      strand_(asio::make_strand(ioc)),
      acceptor_(strand_),
      max_message_bytes_(max_message_bytes) {
  const tcp::endpoint endpoint(asio::ip::make_address(bind_address), port);
  beast::error_code ec;
  acceptor_.open(endpoint.protocol(), ec);
  if (ec) throw std::runtime_error("WebSocket 打开监听失败: " + ec.message());
  acceptor_.set_option(asio::socket_base::reuse_address(true), ec);
  acceptor_.bind(endpoint, ec);
  if (ec) throw std::runtime_error("WebSocket 绑定端口失败: " + ec.message());
  acceptor_.listen(asio::socket_base::max_listen_connections, ec);
  if (ec) throw std::runtime_error("WebSocket listen 失败: " + ec.message());
}

void WsServer::set_message_handler(WsSession::MessageHandler handler) {
  handler_ = std::move(handler);
}

void WsServer::set_close_handler(WsSession::CloseHandler handler) {
  close_handler_ = std::move(handler);
}

void WsServer::start() {
  asio::post(strand_, [self = shared_from_this()]() { self->do_accept(); });
}

void WsServer::stop() {
  stopping_.store(true);
  asio::post(strand_, [self = shared_from_this()]() {
    beast::error_code ec;
    self->acceptor_.cancel(ec);
    self->acceptor_.close(ec);
  });

  std::vector<WsSession::Ptr> sessions;
  {
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    sessions.reserve(sessions_.size());
    for (const auto& entry : sessions_) sessions.push_back(entry.second);
  }
  for (const auto& session : sessions) session->close("SERVER_SHUTDOWN");
}

void WsServer::remove_session(std::uint64_t id) {
  std::lock_guard<std::mutex> lock(sessions_mutex_);
  sessions_.erase(id);
}

void WsServer::do_accept() {
  if (stopping_.load() || !acceptor_.is_open()) return;
  acceptor_.async_accept(asio::bind_executor(
      strand_, [self = shared_from_this()](beast::error_code ec, tcp::socket socket) {
        if (ec) {
          if (ec == boost::asio::error::operation_aborted || self->stopping_.load()) return;
          if (self->acceptor_.is_open()) {
            log_warn("WebSocket accept 失败: " + ec.message());
            self->do_accept();
          }
          return;
        }
        if (self->stopping_.load()) {
          beast::error_code ignored;
          socket.close(ignored);
          return;
        }

        auto session = std::make_shared<WsSession>(
            self->ioc_, std::move(socket), self->max_message_bytes_);
        {
          std::lock_guard<std::mutex> lock(self->sessions_mutex_);
          self->sessions_[session->id()] = session;
        }
        WsSession::CloseHandler close_handler = self->close_handler_;
        session->start(
            self->handler_,
            [weak = self->weak_from_this(), close_handler = std::move(close_handler)](
                WsSession::Ptr closed, std::string reason) mutable {
              if (auto server = weak.lock()) server->remove_session(closed->id());
              if (close_handler) close_handler(std::move(closed), std::move(reason));
            });
        self->do_accept();
      }));
}

}  // namespace cowboy::net
