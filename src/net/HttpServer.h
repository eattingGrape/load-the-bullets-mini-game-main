#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/strand.hpp>

#include <atomic>
#include <memory>
#include <string>

namespace cowboy::net {

// 8080 静态文件服务。只读 GET/HEAD，禁止路径穿越（§9.2）。
// 同时把发往 /ws 的 WebSocket 升级请求透传到本机 ws_port，便于单端口穿透。
class HttpServer : public std::enable_shared_from_this<HttpServer> {
 public:
  HttpServer(boost::asio::io_context& ioc, std::string bind_address,
             unsigned short port, unsigned short ws_port, std::string web_root);

  bool start(std::string& err);
  void stop();

 private:
  class Session;

  void do_accept();

  boost::asio::io_context& ioc_;
  using Strand = boost::asio::strand<boost::asio::io_context::executor_type>;
  Strand strand_;
  boost::asio::ip::tcp::acceptor acceptor_;
  std::string web_root_;  // 已解析为绝对规范路径
  unsigned short ws_port_ = 8888;
  std::atomic<bool> stopping_{false};
};

}  // namespace cowboy::net
