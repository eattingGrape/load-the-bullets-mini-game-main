// T2 单测：PBKDF2 密码哈希与账号输入校验（不依赖 MySQL）。
#include <ctime>
#include <iostream>
#include <string>
#include <vector>

#include "auth/AuthService.h"
#include "util/Crypto.h"
#include "util/Time.h"

namespace {

int g_checks = 0;
int g_failed = 0;

void section(const std::string& name) { std::cout << "\n== " << name << " ==\n"; }

void check(bool ok, const std::string& label) {
  ++g_checks;
  if (!ok) {
    ++g_failed;
    std::cout << "  [FAIL] " << label << "\n";
  }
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

void test_password_hash() {
  section("AC-18 密码哈希格式与校验");

  const std::string hash = cowboy::crypto::make_password_hash("secret123");
  const std::vector<std::string> parts = split(hash, '$');
  check(parts.size() == 4, "格式为 4 段: pbkdf2_sha256$iter$salt$hash");
  if (parts.size() == 4) {
    check(parts[0] == "pbkdf2_sha256", "算法标记正确");
    check(std::stoi(parts[1]) >= 100000, "迭代次数 ≥ 100000");
    std::string salt;
    check(cowboy::crypto::base64_decode(parts[2], salt) && salt.size() == 16, "盐为 16 字节");
  }
  check(hash.find("secret123") == std::string::npos, "哈希中不含明文密码");

  check(cowboy::crypto::verify_password("secret123", hash), "正确密码校验通过");
  check(!cowboy::crypto::verify_password("secret124", hash), "错误密码校验失败");
  check(!cowboy::crypto::verify_password("", hash), "空密码校验失败");

  const std::string other = cowboy::crypto::make_password_hash("secret123");
  check(other != hash, "相同密码两次哈希不同（随机盐）");

  check(!cowboy::crypto::verify_password("x", "not-a-hash"), "非法格式返回 false");
  check(!cowboy::crypto::verify_password("x", "pbkdf2_sha256$abc$x$y"), "迭代次数非数字返回 false");
  check(!cowboy::crypto::verify_password("x", "md5$1$a$b"), "未知算法返回 false");
}

void test_base64() {
  section("Base64 往返");
  // 用显式长度构造，避免首字节 0x00 把 std::string 截断。
  const char raw_chars[] = {'\x00', '\x01', '\xfe', '\xff', ' ',
                            'h',    'e',    'l',    'l',    'o'};
  const std::string raw(raw_chars, sizeof(raw_chars));
  check(raw.size() == 10, "原始串 10 字节（含 0x00）");
  const std::string encoded =
      cowboy::crypto::base64_encode(reinterpret_cast<const unsigned char*>(raw.data()), raw.size());
  std::string decoded;
  check(cowboy::crypto::base64_decode(encoded, decoded), "解码成功");
  check(decoded == raw, "二进制往返一致（含 0x00）");
}

void test_username_rules() {
  section("AC-18 用户名规则（3-20，字母/数字/下划线）");
  check(cowboy::auth::valid_username("abc"), "3 位合法");
  check(cowboy::auth::valid_username("cowboy_01"), "下划线+数字合法");
  check(cowboy::auth::valid_username(std::string(20, 'a')), "20 位合法");
  check(!cowboy::auth::valid_username("ab"), "2 位拒绝");
  check(!cowboy::auth::valid_username(std::string(21, 'a')), "21 位拒绝");
  check(!cowboy::auth::valid_username("牛仔"), "非 ASCII 拒绝");
  check(!cowboy::auth::valid_username("a b"), "空格拒绝");
  check(!cowboy::auth::valid_username("a-b"), "连字符拒绝");
  check(!cowboy::auth::valid_username(""), "空拒绝");
}

void test_password_rules() {
  section("AC-18 密码规则（≥6）");
  check(cowboy::auth::valid_password("123456"), "6 位合法");
  check(!cowboy::auth::valid_password("12345"), "5 位拒绝");
  check(!cowboy::auth::valid_password(""), "空拒绝");
}

void test_display_name_rules() {
  section("AC-18 昵称规则（1-20 个 UTF-8 码点，可重名）");
  check(cowboy::auth::valid_display_name("A"), "1 字符合法");
  check(cowboy::auth::valid_display_name("牛仔A"), "中文合法");
  check(cowboy::auth::valid_display_name(std::string(20, 'a')), "20 字符合法");
  check(!cowboy::auth::valid_display_name(std::string(21, 'a')), "21 字符拒绝");
  check(!cowboy::auth::valid_display_name(""), "空拒绝");
  check(cowboy::auth::utf8_code_point_count("牛仔") == 2, "中文按码点计数");
  check(cowboy::auth::utf8_code_point_count("abc") == 3, "ASCII 按码点计数");
  check(cowboy::auth::utf8_code_point_count("") == 0, "空串计数为 0");
}

void test_shanghai_midnight() {
  section("AC-20 Asia/Shanghai 跨午夜");
  std::tm before{};
  before.tm_year = 2026 - 1900;
  before.tm_mon = 11;
  before.tm_mday = 22;
  before.tm_hour = 15;
  before.tm_min = 59;
  before.tm_sec = 59;
  const std::time_t before_utc = timegm(&before);
  std::tm after = before;
  after.tm_hour = 16;
  after.tm_min = 0;
  after.tm_sec = 0;
  const std::time_t after_utc = timegm(&after);
  check(cowboy::shanghai_date(static_cast<std::int64_t>(before_utc) * 1000) == "2026-12-22",
        "UTC 15:59:59 仍是上海 22 日 23:59:59");
  check(cowboy::shanghai_date(static_cast<std::int64_t>(after_utc) * 1000) == "2026-12-23",
        "UTC 16:00:00 进入上海 23 日");
}

}  // namespace

int main() {
  std::cout << "cowboy auth test\n";
  test_password_hash();
  test_base64();
  test_username_rules();
  test_password_rules();
  test_display_name_rules();
  test_shanghai_midnight();

  std::cout << "\n----------------------------------------\n";
  std::cout << "断言总数: " << g_checks << "  失败: " << g_failed << "\n";
  if (g_failed == 0) {
    std::cout << "PASS: 认证相关用例全部通过\n";
    return 0;
  }
  std::cout << "FAIL: 存在失败用例\n";
  return 1;
}
