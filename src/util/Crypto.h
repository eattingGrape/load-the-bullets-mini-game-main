#pragma once

#include <string>

namespace cowboy::crypto {

// PBKDF2-HMAC-SHA256（§6.1）：随机 16 字节盐，迭代 ≥100000，
// 存储格式 pbkdf2_sha256$iter$salt_b64$hash_b64。
// 阻塞调用，禁止在 io_context 线程上执行。
std::string make_password_hash(const std::string& password);

// 校验密码；格式非法或密码不匹配均返回 false。使用常量时间比较。
bool verify_password(const std::string& password, const std::string& stored);

// 供测试注入较低的迭代次数，生产路径不要调用。
std::string make_password_hash_with_iterations(const std::string& password, int iterations);

std::string base64_encode(const unsigned char* data, std::size_t length);
bool base64_decode(const std::string& text, std::string& out);

}  // namespace cowboy::crypto
