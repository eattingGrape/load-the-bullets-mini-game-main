#include "net/HttpServer.h"

#include <boost/asio/bind_executor.hpp>
#include <boost/asio/buffer.hpp>
#include <boost/asio/buffers_iterator.hpp>
#include <boost/asio/dispatch.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/version.hpp>
#include <boost/beast/websocket.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>

#include "util/Log.h"

namespace cowboy::net {
namespace {

namespace beast = boost::beast;
namespace http = beast::http;
namespace asio = boost::asio;
using tcp = asio::ip::tcp;

constexpr std::size_t kMaxRequestBytes = 8 * 1024;

std::string content_type_for(const std::string& extension) {
  if (extension == ".html" || extension == ".htm") return "text/html; charset=utf-8";
  if (extension == ".css") return "text/css; charset=utf-8";
  if (extension == ".js" || extension == ".mjs") return "application/javascript; charset=utf-8";
  if (extension == ".json") return "application/json; charset=utf-8";
  if (extension == ".svg") return "image/svg+xml";
  if (extension == ".png") return "image/png";
  if (extension == ".jpg" || extension == ".jpeg") return "image/jpeg";
  if (extension == ".ico") return "image/x-icon";
  if (extension == ".woff2") return "font/woff2";
  if (extension == ".txt") return "text/plain; charset=utf-8";
  return "application/octet-stream";
}

int hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// %2e%2e%2f 这类编码必须在比较 ".." 之前还原（AC-22 安全项）。
std::string percent_decode(const std::string& input) {
  std::string out;
  out.reserve(input.size());
  for (std::size_t i = 0; i < input.size(); ++i) {
    if (input[i] == '%' && i + 2 < input.size()) {
      const int hi = hex_value(input[i + 1]);
      const int lo = hex_value(input[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }
    }
    out.push_back(input[i]);
  }
  return out;
}

// 把请求 target 映射到 web_root 内的真实文件；越界返回 false。
bool resolve_path(const std::string& web_root, const std::string& raw_target,
                  std::string& absolute_path) {
  std::string target = raw_target;
  const std::size_t query = target.find('?');
  if (query != std::string::npos) target.resize(query);
  target = percent_decode(target);

  if (target.empty() || target[0] != '/') return false;
  if (target.find('\0') != std::string::npos) return false;
  if (target == "/") target = "/index.html";

  std::error_code ec;
  const std::filesystem::path root = std::filesystem::weakly_canonical(web_root, ec);
  if (ec) return false;

  // 去掉前导 '/' 后拼接，再用 canonical 消解 ".."。
  const std::filesystem::path candidate =
      std::filesystem::weakly_canonical(root / target.substr(1), ec);
  if (ec) return false;

  const std::string root_str = root.string();
  const std::string cand_str = candidate.string();
  if (cand_str.size() <= root_str.size() ||
      cand_str.compare(0, root_str.size(), root_str) != 0 ||
      (root_str != "/" && cand_str[root_str.size()] != '/')) {
    return false;
  }

  absolute_path = cand_str;
  return true;
}

}  // namespace

class HttpServer::Session : public std::enable_shared_from_this<HttpServer::Session> {
 public:
  Session(tcp::socket&& socket, std::string web_root, unsigned short ws_port,
          asio::io_context& ioc)
      : stream_(std::move(socket)),
        strand_(asio::make_strand(ioc)),
        upstream_(strand_),
        web_root_(std::move(web_root)),
        ws_port_(ws_port) {}

  void run() {
    // HTTP 会话自成一体，无跨线程共享状态，直接在当前执行器上开始读。
    do_read();
  }

 private:
  using Strand = asio::strand<asio::io_context::executor_type>;
  static constexpr std::size_t kProxyBufferBytes = 16 * 1024;

  static bool is_ws_target(beast::string_view target) {
    std::string value(target);
    const std::size_t query = value.find('?');
    if (query != std::string::npos) value.resize(query);
    return value == "/ws";
  }

  void do_read() {
    parser_.emplace();
    parser_->body_limit(kMaxRequestBytes);
    parser_->header_limit(kMaxRequestBytes);
    http::async_read(stream_, buffer_, *parser_,
                     beast::bind_front_handler(&Session::on_read, shared_from_this()));
  }

  void on_read(beast::error_code ec, std::size_t) {
    if (ec == http::error::end_of_stream) return close();
    if (ec) return;  // 读失败直接放弃，避免把错误放大成崩溃

    const http::request<http::string_body>& req = parser_->get();
    if (req.method() == http::verb::get && beast::websocket::is_upgrade(req) &&
        is_ws_target(req.target())) {
      return start_ws_proxy(req);
    }
    if (req.method() != http::verb::get && req.method() != http::verb::head) {
      return send_text(req, http::status::method_not_allowed, "Method Not Allowed");
    }

    std::string path;
    if (!resolve_path(web_root_, std::string(req.target()), path)) {
      return send_text(req, http::status::not_found, "Not Found");
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) return send_text(req, http::status::not_found, "Not Found");

    std::ostringstream content;
    content << file.rdbuf();
    const std::string body = content.str();

    http::response<http::string_body> res{http::status::ok, req.version()};
    res.set(http::field::server, "cowboy");
    res.set(http::field::content_type,
            content_type_for(std::filesystem::path(path).extension().string()));
    res.set(http::field::cache_control, "no-store");
    res.keep_alive(false);
    if (req.method() == http::verb::head) {
      // HEAD 无 body，但 content-length 必须反映真实文件大小。
      res.body().clear();
      res.content_length(body.size());
    } else {
      res.body() = body;
      res.prepare_payload();
    }
    write_response(std::move(res));
  }

  void send_text(const http::request<http::string_body>& req, http::status status,
                 const std::string& text) {
    http::response<http::string_body> res{status, req.version()};
    res.set(http::field::server, "cowboy");
    res.set(http::field::content_type, "text/plain; charset=utf-8");
    res.keep_alive(false);
    res.body() = text;
    res.prepare_payload();
    write_response(std::move(res));
  }

  void write_response(http::response<http::string_body>&& res) {
    auto response = std::make_shared<http::response<http::string_body>>(std::move(res));
    http::async_write(
        stream_, *response,
        [self = shared_from_this(), response](beast::error_code ec, std::size_t) {
          if (ec) return;
          self->close();
        });
  }

  void close() {
    beast::error_code ec;
    stream_.socket().shutdown(tcp::socket::shutdown_send, ec);
  }

  // 把 /ws 的 WebSocket 升级请求原样转发到本机 WsServer，并在两条 TCP 连接间双向透传字节。
  // 握手、帧与心跳仍由 WsSession 负责，这里不解析 WebSocket 内容。
  void start_ws_proxy(const http::request<http::string_body>& req) {
    std::ostringstream head;
    head << req.method_string() << ' ' << req.target()
         << (req.version() == 11 ? " HTTP/1.1\r\n" : " HTTP/1.0\r\n");
    for (const auto& field : req) {
      head << field.name_string() << ": " << field.value() << "\r\n";
    }
    head << "\r\n";
    request_head_ = head.str();
    // 握手头之后若已有字节被预读进缓冲区，原样透传给 WS 端口。
    const auto data = buffer_.data();
    for (auto it = asio::buffers_begin(data); it != asio::buffers_end(data); ++it) {
      request_head_.push_back(static_cast<char>(*it));
    }
    buffer_.consume(buffer_.size());

    const tcp::endpoint endpoint(asio::ip::make_address("127.0.0.1"), ws_port_);
    upstream_.async_connect(
        endpoint,
        asio::bind_executor(strand_, [self = shared_from_this()](beast::error_code connect_ec) {
          if (connect_ec) return self->close_proxy();
          auto head_buffer = std::make_shared<std::string>(std::move(self->request_head_));
          asio::async_write(
              self->upstream_, asio::buffer(*head_buffer),
              asio::bind_executor(
                  self->strand_,
                  [self, head_buffer](beast::error_code write_ec, std::size_t) {
                    if (write_ec) return self->close_proxy();
                    self->pump_client_to_upstream();
                    self->pump_upstream_to_client();
                  }));
        }));
  }

  void pump_client_to_upstream() {
    stream_.socket().async_read_some(
        asio::buffer(client_buf_),
        asio::bind_executor(
            strand_, [self = shared_from_this()](beast::error_code ec, std::size_t n) {
              if (ec || n == 0) return self->close_proxy();
              asio::async_write(
                  self->upstream_, asio::buffer(self->client_buf_.data(), n),
                  asio::bind_executor(
                      self->strand_,
                      [self](beast::error_code write_ec, std::size_t) {
                        if (write_ec) return self->close_proxy();
                        self->pump_client_to_upstream();
                      }));
            }));
  }

  void pump_upstream_to_client() {
    upstream_.async_read_some(
        asio::buffer(server_buf_),
        asio::bind_executor(
            strand_, [self = shared_from_this()](beast::error_code ec, std::size_t n) {
              if (ec || n == 0) return self->close_proxy();
              asio::async_write(
                  self->stream_.socket(), asio::buffer(self->server_buf_.data(), n),
                  asio::bind_executor(
                      self->strand_,
                      [self](beast::error_code write_ec, std::size_t) {
                        if (write_ec) return self->close_proxy();
                        self->pump_upstream_to_client();
                      }));
            }));
  }

  void close_proxy() {
    if (proxy_closed_) return;
    proxy_closed_ = true;
    beast::error_code ec;
    stream_.socket().cancel(ec);
    stream_.socket().shutdown(tcp::socket::shutdown_both, ec);
    stream_.socket().close(ec);
    upstream_.cancel(ec);
    upstream_.shutdown(tcp::socket::shutdown_both, ec);
    upstream_.close(ec);
  }

  beast::tcp_stream stream_;
  Strand strand_;
  tcp::socket upstream_;
  beast::flat_buffer buffer_;
  std::optional<http::request_parser<http::string_body>> parser_;
  std::string web_root_;
  unsigned short ws_port_ = 8888;
  std::string request_head_;
  std::array<char, kProxyBufferBytes> client_buf_{};
  std::array<char, kProxyBufferBytes> server_buf_{};
  bool proxy_closed_ = false;
};

HttpServer::HttpServer(boost::asio::io_context& ioc, std::string bind_address,
                       unsigned short port, unsigned short ws_port, std::string web_root)
    : ioc_(ioc),
      strand_(asio::make_strand(ioc)),
      acceptor_(strand_),
      web_root_(std::move(web_root)),
      ws_port_(ws_port) {
  const tcp::endpoint endpoint(asio::ip::make_address(bind_address), port);
  beast::error_code ec;
  acceptor_.open(endpoint.protocol(), ec);
  if (ec) throw std::runtime_error("HTTP 打开监听失败: " + ec.message());
  acceptor_.set_option(asio::socket_base::reuse_address(true), ec);
  acceptor_.bind(endpoint, ec);
  if (ec) throw std::runtime_error("HTTP 绑定端口失败: " + ec.message());
  acceptor_.listen(asio::socket_base::max_listen_connections, ec);
  if (ec) throw std::runtime_error("HTTP listen 失败: " + ec.message());
}

bool HttpServer::start(std::string& err) {
  (void)err;
  asio::post(strand_, [self = shared_from_this()]() { self->do_accept(); });
  return true;
}

void HttpServer::stop() {
  stopping_.store(true);
  asio::post(strand_, [self = shared_from_this()]() {
    beast::error_code ec;
    self->acceptor_.cancel(ec);
    self->acceptor_.close(ec);
  });
}

void HttpServer::do_accept() {
  if (stopping_.load() || !acceptor_.is_open()) return;
  acceptor_.async_accept(asio::bind_executor(
      strand_, [self = shared_from_this()](beast::error_code ec, tcp::socket socket) {
        if (ec) {
          if (ec == boost::asio::error::operation_aborted || self->stopping_.load()) return;
          if (self->acceptor_.is_open()) {
            log_warn("HTTP accept 失败: " + ec.message());
            self->do_accept();
          }
          return;
        }
        if (self->stopping_.load()) {
          beast::error_code ignored;
          socket.close(ignored);
          return;
        }
        std::make_shared<Session>(std::move(socket), self->web_root_, self->ws_port_, self->ioc_)
            ->run();
        self->do_accept();
      }));
}

}  // namespace cowboy::net
