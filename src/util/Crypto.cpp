#include "util/Crypto.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <cstdlib>
#include <cstring>
#include <vector>

namespace cowboy::crypto {
namespace {

constexpr int kIterations = 100000;
constexpr std::size_t kSaltBytes = 16;
constexpr std::size_t kHashBytes = 32;
constexpr const char* kPrefix = "pbkdf2_sha256";

std::vector<unsigned char> derive(const std::string& password,
                                  const std::vector<unsigned char>& salt, int iterations,
                                  std::size_t out_bytes) {
  std::vector<unsigned char> out(out_bytes, 0);
  const int ok = PKCS5_PBKDF2_HMAC(
      password.data(), static_cast<int>(password.size()), salt.data(),
      static_cast<int>(salt.size()), iterations, EVP_sha256(),
      static_cast<int>(out_bytes), out.data());
  if (ok != 1) return {};
  return out;
}

std::vector<std::string> split(const std::string& text, char separator) {
  std::vector<std::string> parts;
  std::string current;
  for (char c : text) {
    if (c == separator) {
      parts.push_back(current);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  parts.push_back(current);
  return parts;
}

}  // namespace

std::string base64_encode(const unsigned char* data, std::size_t length) {
  if (length == 0) return {};
  std::string out(4 * ((length + 2) / 3), '\0');
  const int written = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()), data,
                                      static_cast<int>(length));
  if (written < 0) return {};
  out.resize(static_cast<std::size_t>(written));
  return out;
}

bool base64_decode(const std::string& text, std::string& out) {
  if (text.empty() || text.size() % 4 != 0) return false;
  out.assign(3 * (text.size() / 4), '\0');
  const int written = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(out.data()),
                                      reinterpret_cast<const unsigned char*>(text.data()),
                                      static_cast<int>(text.size()));
  if (written < 0) return false;
  std::size_t length = static_cast<std::size_t>(written);
  // EVP_DecodeBlock 会把 '=' 填充也算作字节，需要按填充数修正。
  for (std::size_t i = text.size(); i > 0; --i) {
    if (text[i - 1] == '=') {
      --length;
    } else {
      break;
    }
  }
  out.resize(length);
  return true;
}

std::string make_password_hash_with_iterations(const std::string& password, int iterations) {
  if (iterations < 1) return {};
  std::vector<unsigned char> salt(kSaltBytes, 0);
  if (RAND_bytes(salt.data(), static_cast<int>(salt.size())) != 1) return {};

  const std::vector<unsigned char> hash = derive(password, salt, iterations, kHashBytes);
  if (hash.empty()) return {};

  return std::string(kPrefix) + "$" + std::to_string(iterations) + "$" +
         base64_encode(salt.data(), salt.size()) + "$" +
         base64_encode(hash.data(), hash.size());
}

std::string make_password_hash(const std::string& password) {
  return make_password_hash_with_iterations(password, kIterations);
}

bool verify_password(const std::string& password, const std::string& stored) {
  const std::vector<std::string> parts = split(stored, '$');
  if (parts.size() != 4) return false;
  if (parts[0] != kPrefix) return false;

  int iterations = 0;
  try {
    iterations = std::stoi(parts[1]);
  } catch (const std::exception&) {
    return false;
  }
  if (iterations < 1) return false;

  std::string salt;
  std::string expected;
  if (!base64_decode(parts[2], salt)) return false;
  if (!base64_decode(parts[3], expected)) return false;
  if (salt.empty() || expected.empty()) return false;

  const std::vector<unsigned char> salt_bytes(salt.begin(), salt.end());
  const std::vector<unsigned char> actual =
      derive(password, salt_bytes, iterations, expected.size());
  if (actual.size() != expected.size()) return false;

  return CRYPTO_memcmp(actual.data(), expected.data(), actual.size()) == 0;
}

}  // namespace cowboy::crypto
