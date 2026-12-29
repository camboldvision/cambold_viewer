// SPDX-License-Identifier: Apache-2.0
#include "ota.hpp"
#include "ota_public.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#endif
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fstream>
#include <memory>
#include <regex>
#include <thread>
#include <set>
#include <stdexcept>
#include <vector>

namespace cambold::ota
{
namespace
{
using namespace std;
using namespace std::chrono_literals;
using Clock = chrono::steady_clock;
using Bytes = vector<uint8_t>;
void require(bool ok, const string &why)
{
    if (!ok)
        throw runtime_error(why);
}
string hex(const uint8_t *ptr, size_t n)
{
    string r;
    const char *alphabet = "0123456789abcdef";
    for (size_t i = 0; i < n; i++)
    {
        r += alphabet[ptr[i] >> 4];
        r += alphabet[ptr[i] & 15];
    }
    return r;
}
Bytes publicKey()
{
    const string pk = CB_OTA_PUBLIC;
    require(pk.size() == 130 && pk.substr(0, 2) == "04", "public key");
    Bytes raw(65);
    for (size_t i = 0; i < raw.size(); ++i)
        raw[i] = uint8_t(stoul(pk.substr(i * 2, 2), nullptr, 16));
    return raw;
}
#ifdef _WIN32
struct Provider
{
    BCRYPT_ALG_HANDLE h{};
    Provider(LPCWSTR s)
    {
        require(!BCryptOpenAlgorithmProvider(&h, s, nullptr, 0), "CNG");
    }
    ~Provider()
    {
        BCryptCloseAlgorithmProvider(h, 0);
    }
};
struct SHA
{
    Provider alg{BCRYPT_SHA256_ALGORITHM};
    BCRYPT_HASH_HANDLE h{};
    SHA()
    {
        require(!BCryptCreateHash(alg.h, &h, nullptr, 0, nullptr, 0, 0), "SHA256");
    }
    ~SHA()
    {
        BCryptDestroyHash(h);
    }
    void add(uint8_t *p, size_t n)
    {
        require(!BCryptHashData(h, p, ULONG(n), 0), "hash");
    }
    Bytes finish()
    {
        Bytes b(32);
        require(!BCryptFinishHash(h, b.data(), 32, 0), "digest");
        return b;
    }
};
void verify(Bytes &digest, uint8_t *signature)
{
    Provider alg(BCRYPT_ECDSA_P256_ALGORITHM);
    struct Key
    {
        BCRYPT_ECCKEY_BLOB header{BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32};
        uint8_t xy[64]{};
    } key;
    const auto raw = publicKey();
    copy(raw.begin() + 1, raw.end(), key.xy);
    BCRYPT_KEY_HANDLE pub{};
    require(!BCryptImportKeyPair(alg.h, nullptr, BCRYPT_ECCPUBLIC_BLOB, &pub, (PUCHAR)&key,
                                 sizeof(key), 0),
            "public key");
    auto status = BCryptVerifySignature(pub, nullptr, digest.data(), 32, signature, 64, 0);
    BCryptDestroyKey(pub);
    require(status == 0, "signature");
}
#else
struct SHA
{
    unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx{EVP_MD_CTX_new(), EVP_MD_CTX_free};
    SHA()
    {
        require(ctx && EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) == 1, "SHA256");
    }
    void add(const uint8_t *data, size_t size)
    {
        require(EVP_DigestUpdate(ctx.get(), data, size) == 1, "hash");
    }
    Bytes finish()
    {
        Bytes result(32);
        unsigned int n = 0;
        require(EVP_DigestFinal_ex(ctx.get(), result.data(), &n) == 1 && n == result.size(), "digest");
        return result;
    }
};
void verify(const Bytes &digest, const uint8_t *signature)
{
    // SubjectPublicKeyInfo for id-ecPublicKey / prime256v1, followed by the pinned X9.63 point.
    Bytes spki{0x30,0x59,0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
               0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0x03,0x42,0x00};
    const auto raw = publicKey();
    spki.insert(spki.end(), raw.begin(), raw.end());
    const unsigned char *p = spki.data();
    unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> pub{
        d2i_PUBKEY(nullptr, &p, long(spki.size())), EVP_PKEY_free};
    require(pub && p == spki.data() + spki.size(), "public key");

    // CBOTA02 stores fixed-width r || s. EVP expects an ASN.1 DER signature.
    unique_ptr<ECDSA_SIG, decltype(&ECDSA_SIG_free)> sig{ECDSA_SIG_new(), ECDSA_SIG_free};
    unique_ptr<BIGNUM, decltype(&BN_free)> r{BN_bin2bn(signature, 32, nullptr), BN_free};
    unique_ptr<BIGNUM, decltype(&BN_free)> s{BN_bin2bn(signature + 32, 32, nullptr), BN_free};
    require(sig && r && s && ECDSA_SIG_set0(sig.get(), r.get(), s.get()) == 1, "signature");
    r.release();
    s.release();
    int n = i2d_ECDSA_SIG(sig.get(), nullptr);
    require(n > 0 && n <= 72, "signature");
    Bytes der(static_cast<size_t>(n));
    auto *out = der.data();
    require(i2d_ECDSA_SIG(sig.get(), &out) == n, "signature");
    unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctx{
        EVP_PKEY_CTX_new(pub.get(), nullptr), EVP_PKEY_CTX_free};
    require(ctx && EVP_PKEY_verify_init(ctx.get()) == 1 &&
            EVP_PKEY_CTX_set_signature_md(ctx.get(), EVP_sha256()) == 1 &&
            EVP_PKEY_verify(ctx.get(), der.data(), der.size(), digest.data(), digest.size()) == 1,
            "signature");
}
#endif
void readExact(ifstream &f, uint8_t *b, size_t n)
{
    require(bool(f.read((char *)b, n)), "truncated");
}
struct Input
{
    ifstream f;
    Package pkg;
    size_t agentOffset{}, agentSize{};
    string agentDigest;
    nlohmann::json parts;
    explicit Input(const filesystem::path &path) : f(path, ios::binary | ios::ate)
    {
        require(bool(f), "open");
        pkg.size = uint64_t(f.tellg());
        require(pkg.size >= 76 && pkg.size <= 2147483648ULL, "size");
        f.seekg(0);
        Bytes header(76);
        readExact(f, header.data(), 76);
        uint32_t len;
        memcpy(&len, header.data() + 8, 4);
        require(!memcmp(header.data(), "CBOTA02\n", 8) && len > 0 && len <= 4096, "header");
        Bytes body(len);
        readExact(f, body.data(), len);
        SHA h;
        h.add(header.data(), 12);
        h.add(body.data(), len);
        auto digest = h.finish();
        verify(digest, header.data() + 12);
        pkg.id = hex(digest.data(), digest.size());
        auto m = nlohmann::json::parse(body);
        require(m.at("model") == "CamBold-C1", "model");
        pkg.version = m.at("version");
        // The firmware release has no patch field. Any minor within this major is usable.
        require(pkg.version.size() <= 48 &&
                    regex_match(pkg.version, regex(R"((0|[1-9][0-9]*)\.(0|[1-9][0-9]*))")),
                "version");
        require(pkg.version.substr(0, pkg.version.find('.')) == to_string(CB_SDK_VERSION_MAJOR),
                "incompatible");
        parts = m.at("parts");
        require(parts.is_array() && parts.size() >= 2 && parts[0].at("name") == "agent", "parts");
        agentOffset = 76 + len;
        agentSize = parts[0].at("wire").get<size_t>();
        agentDigest = parts[0].at("digest");
        require(agentSize > 0 && agentSize <= 64 * 1024 * 1024 &&
                    regex_match(agentDigest, regex("[0-9a-f]{64}")),
                "agent");
        set<string> names;
        uint64_t total = agentOffset;
        for (auto &p : parts)
        {
            string name = p.at("name");
            auto n = p.at("wire").get<uint64_t>();
            require(n && n <= pkg.size - total && names.insert(name).second, "size");
            total += n;
            if (name != "agent" && name != "recovery")
                pkg.contents += (pkg.contents.empty() ? "" : " + ") + name;
        }
        require(total == pkg.size, "size");
        if (pkg.contents.empty())
            pkg.contents = "Recovery";
    }
    void validate(const atomic<bool> &stop)
    {
        Bytes buf(1024 * 1024);
        for (auto &p : parts)
        {
            SHA h;
            auto n = p.at("wire").get<uint64_t>();
            while (n)
            {
                require(!stop, "cancelled");
                size_t amount = min<uint64_t>(buf.size(), n);
                readExact(f, buf.data(), amount);
                h.add(buf.data(), amount);
                n -= amount;
            }
            auto d = h.finish();
            require(p.at("digest") == hex(d.data(), 32), "digest");
        }
    }
};
string lower(string a)
{
    for (char &c : a)
        if (c >= 'A' && c <= 'Z')
            c += 32;
    return a;
}
class Session
{
    cb_t *host;
    const atomic<bool> &stop;
    string buf;

  public:
    const string serial;
    Session(cb_t *h, string s, const atomic<bool> &cancelled)
        : host(h), stop(cancelled), serial(lower(s))
    {
        require(regex_match(serial, regex("cambold-[0-9a-f]{16}")) &&
                    serial != "cambold-0000000000000000",
                "serial");
    }
    bool online()
    {
        char s[160]{}, p[128]{};
        return cb_connected(host) && cb_get_device_serial(host, s, sizeof s) > 0 &&
               lower(s) == serial && cb_get_debug_port(host, p, sizeof p) > 0 &&
               string(p) == "bulk-debug";
    }
    void sendBytes(const uint8_t *data, size_t size)
    {
        auto until = Clock::now() + 12s;
        for (size_t pos = 0; pos < size;)
        {
            require(!stop && online(), "disconnected");
            const auto n = min<size_t>(64 * 1024, size - pos);
            const int r = cb_debug_write(host, data + pos, n);
            if (r == -EAGAIN && Clock::now() < until)
            {
                this_thread::sleep_for(200us);
                continue;
            }
            require(!r, "transport");
            pos += n;
            until = Clock::now() + 12s;
        }
    }
    void send(const string &msg)
    {
        sendBytes(reinterpret_cast<const uint8_t *>(msg.data()), msg.size());
    }
    void read(int ms)
    {
        require(!stop, "cancelled");
        uint8_t b[8192];
        int n = cb_debug_read(host, b, sizeof b, ms);
        require(n >= 0, "read");
        for (int i = 0; i < n; i++)
            if (b[i] != '\r')
                buf += char(b[i]);
        require(buf.size() < 65536, "terminal");
    }
    void expect(string token, int secs = 15)
    {
        auto until = Clock::now() + chrono::seconds(secs);
        for (;;)
        {
            auto ix = buf.find(token);
            if (ix != string::npos)
            {
                buf.erase(0, ix + token.size());
                return;
            }
            auto bad = buf.find("CB2 ERROR ");
            if (bad != string::npos)
            {
                const auto end = buf.find('\n', bad);
                if (end != string::npos)
                    throw runtime_error(buf.substr(bad + 10, min<size_t>(end - bad - 10, 180)));
            }
            require(online(), "disconnected");
            require(buf.find("\nCB2 EXIT") == string::npos, "bootstrap");
            require(Clock::now() < until, "timeout " + token.substr(0, 13));
            read(100);
        }
    }
    string prompt(int ms)
    {
        static const regex ansi(R"(\x1b(?:\[[0-?]*[ -/]*[@-~]|\][^\x07]*\x07))");
        auto until = Clock::now() + chrono::milliseconds(ms);
        while (Clock::now() < until)
        {
            require(online(), "disconnected");
            read(100);
            string s = regex_replace(buf, ansi, "");
            auto end = s.find_last_not_of(" \n\t");
            if (end == string::npos)
                continue;
            s.resize(end + 1);
            s = lower(s.substr(s.find_last_of('\n') + 1));
            string state;
            if (s == "login:" || s == "cambold login:")
                state = "login";
            else if (s == "password:")
                state = "password";
            else if (s.size() < 256 && (s.back() == '$' || s.back() == '#'))
                state = "shell";
            else if (s.find("login incorrect") != string::npos)
                state = "denied";
            else
                continue;
            // A read can end on an old prompt while the banner is still arriving.
            const auto n = buf.size();
            read(80);
            if (n == buf.size())
                return state;
        }
        return "";
    }
    string login(bool *opened = nullptr)
    {
        require(online(), "disconnected");
        auto nextPrompt = [&](const string &input, int timeout)
        {
            buf.clear();
            if (!input.empty())
                send(input);
            return prompt(timeout);
        };
        // The terminal may have consumed the prompt. For a version query, leave
        // inherited password prompts alone and only log out sessions we open.
        auto p = nextPrompt("", 180);
        if (p != "password" && p != "denied" && (!opened || p.empty()))
            p = nextPrompt("\025\r", opened ? 2500 : 8000);
        if (opened && p != "login" && p != "shell")
            throw runtime_error("login");
        if (p == "password")
            p = nextPrompt("\003", 8000);
        // Submitting an empty line at a hidden password prompt can produce
        // "Login incorrect" before getty asks for a new username.
        if (p == "denied")
            p = nextPrompt("", 9000);
        if (p == "login")
        {
            p = nextPrompt("cambold\r", 10000);
            if (p == "login")
                p = nextPrompt("cambold\r", 10000);
            if (p == "password")
                p = nextPrompt("cambold\r", 22000);
            if (opened && p == "shell")
                *opened = true;
        }
        require(p == "shell", "login");
        buf.clear();
        send(" sudo -n /bin/sh -c 'grep -aq rk3576-icore-3576q38-stereo-imu "
             "/proc/device-tree/compatible && printf \"\\nC%s %s %s\\n\" BDEVICE \"$(tr -d "
             "\"\\000\" </proc/device-tree/serial-number|tr A-F a-f)\" \"$(cat "
             "/proc/sys/kernel/random/boot_id)\"'\r");
        expect("\nCBDEVICE " + serial.substr(8) + " ");
        auto until = Clock::now() + 5s;
        while (buf.find('\n') == string::npos)
        {
            read(150);
            require(online() && Clock::now() < until, "disconnected");
        }
        auto boot = buf.substr(0, buf.find('\n'));
        require(regex_match(boot, regex("[a-f0-9-]{36}")), "identity");
        buf.clear();
        return boot;
    }
    string readReceipt()
    {
        bool opened = false;
        auto logout = [&] {
            if (!opened || !online()) return;
            opened = false;
            send("exit\r");
            this_thread::sleep_for(300ms);
        };
        try
        {
            login(&opened);
            send(" sudo -n /bin/sh -c 'printf \"\\nC%s \" BVERSION; "
                 "if test -f /userdata/.cambold-ota/result; then "
                 "head -c 160 /userdata/.cambold-ota/result; fi; printf \"\\nC%s\\n\" BEND'\r");
            expect("\nCBVERSION ", 5);
            const auto end = Clock::now() + 5s;
            const string marker = "\nCBEND\n";
            while (buf.find(marker) == string::npos)
            {
                require(online() && Clock::now() < end, "disconnected");
                read(100);
            }
            const string line = buf.substr(0, buf.find(marker));
            smatch match;
            // Earlier packages included build dates and component names.
            const bool ok = regex_match(line, match,
                regex(R"(OK [0-9a-f]{64} ([A-Za-z0-9._+-]{1,48}) [0-9a-f]{32}\n?)"));
            logout();
            if (!ok && !line.empty()) throw runtime_error("receipt");
            return ok ? match[1].str() : string{};
        }
        catch (...)
        {
            try { logout(); } catch (...) {}
            throw;
        }
    }
    void bootstrap(Input &in, const string &tx)
    {
        // Keep timeout in the foreground process group. A background reader
        // on the controlling tty can otherwise be suspended by SIGTTIN.
        const auto len = to_string(in.agentSize);
        auto script = string("set -eu; umask 077; test \"$(stat -f -c %T /dev/shm)\" = tmpfs; ") +
                      "d=$(mktemp -d /dev/shm/c1ota.XXXXXXXX); t=$(stty -g); " +
                      "trap 'stty \"$t\"; rm -f -- \"$d/a\"; rmdir \"$d\"; printf "
                      "\"\\nCB2 EXIT\\n\"' EXIT; " +
                      "trap 'exit 1' HUP INT TERM; stty raw -echo -ixon -ixoff; "
                      "printf \"\\nCB2 %s " + tx + "\\n\" LOAD; " +
                      "timeout --foreground 90 head -c " + len +
                      " >\"$d/a\"; echo \"" + in.agentDigest +
                      "  $d/a\" | sha256sum -c --status; chmod 700 \"$d/a\"; " +
                      "timeout --foreground 2400 \"$d/a\" " + serial.substr(8) + " " + tx + " " +
                      to_string(in.pkg.size);
        string cmd = " sudo -n /bin/sh -c '";
        for (char c : script)
        {
            if (c == '\'')
                cmd += "'\\''";
            else
                cmd += c;
        }
        cmd += "'\r";
        send(cmd);
        expect("\nCB2 LOAD " + tx + "\n");
        in.f.seekg(in.agentOffset);
        Bytes block(256 * 1024);
        for (size_t pos = 0; pos < in.agentSize;)
        {
            const size_t n = min(block.size(), in.agentSize - pos);
            readExact(in.f, block.data(), n);
            sendBytes(block.data(), n);
            pos += n;
        }
        expect("CB2 READY " + tx + "\n", 50);
    }
    void transfer(Input &in, const string &tx, Progress report)
    {
        // The running agent restores its signed bytes from tmpfs. Send only
        // the signed header/manifest and the remaining components.
        const uint64_t prefix = in.agentOffset + in.agentSize;
        in.f.seekg(0);
        Bytes block(4 * 1024 * 1024);
        readExact(in.f, block.data(), in.agentOffset);
        sendBytes(block.data(), in.agentOffset);
        expect("CB2 DATA " + to_string(prefix) + "\n", 20);
        in.f.seekg(prefix);
        report("upload", 6);
        for (uint64_t pos = prefix; pos < in.pkg.size;)
        {
            const size_t n = min<uint64_t>(block.size(), in.pkg.size - pos);
            readExact(in.f, block.data(), n);
            sendBytes(block.data(), n);
            pos += n;
            expect("CB2 ACK " + to_string(pos) + "\n", 45);
            report("upload", 6 + int((pos - prefix) * 75 / (in.pkg.size - prefix)));
        }
        report("check", 82);
        expect("CB2 VERIFIED " + in.pkg.id + "\n", 180);
        send(tx);
        report("install", 87);
        expect("CB2 REBOOT\n", 150);
    }
    void confirm(const Input &in, const string &tx, const string &boot, Progress report)
    {
        report("reboot", 91);
        auto end = Clock::now() + chrono::minutes(6);
        auto leave = Clock::now() + 35s;
        while (online())
        {
            require(!stop && Clock::now() < leave, "reboot");
            read(150);
            require(buf.find("CB2 ERROR ") == string::npos, "reboot");
        }
        while (!online())
        {
            require(!stop && Clock::now() < end, "reconnect");
            this_thread::sleep_for(250ms);
        }
        report("reconnect", 97);
        require(login() != boot, "same boot");
        const string ok = "OK " + in.pkg.id + " " + in.pkg.version + " " + tx;
        send(" sudo -n /bin/sh -c 'printf \"\\nC%s \" BRESULT; cat /userdata/.cambold-ota/result; "
             "echo; if systemctl is-active --quiet stereo-imu-capture.service && systemctl "
             "is-active --quiet soc-uvc-broker.service; then printf \"\\nC%s\\n\" BHEALTH; fi'\r");
        expect("\nCBRESULT ");
        expect(ok + "\n", 8);
        expect("\nCBHEALTH\n", 10);
        send("exit\r");
        this_thread::sleep_for(300ms);
    }
};
} // namespace
Package inspect(const std::filesystem::path &path)
{
    return Input(path).pkg;
}
Package verifyPackage(const std::filesystem::path &path)
{
    Input in(path);
    in.validate(std::atomic<bool>{false});
    return in.pkg;
}
std::string readVersion(cb_t *host, std::string serial, const std::atomic<bool> &stop)
{
    return Session(host, std::move(serial), stop).readReceipt();
}
void install(cb_t *host, std::string serial, const std::filesystem::path &path,
             const std::string &id, const std::atomic<bool> &stop, Progress report)
{
    report("verify", 1);
    Input in(path);
    require(id == in.pkg.id, "changed");
    in.validate(stop);
    Session s(host, serial, stop);
    uint8_t random[16];
#ifdef _WIN32
    require(!BCryptGenRandom(nullptr, random, sizeof random, BCRYPT_USE_SYSTEM_PREFERRED_RNG),
            "random");
#else
    require(RAND_bytes(random, sizeof random) == 1, "random");
#endif
    auto tx = hex(random, 16);
    report("connect", 3);
    auto boot = s.login();
    report("prepare", 4);
    s.bootstrap(in, tx);
    s.transfer(in, tx, report);
    s.confirm(in, tx, boot, report);
    report("done", 100);
}
} // namespace cambold::ota
