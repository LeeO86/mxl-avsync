#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "config.hpp"
#include "route.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace avsync;

namespace {

// Settings of one test; everything else is unset.
struct Environment {
    explicit Environment(std::map<std::string, std::string> values) : values(std::move(values))
    {
        ::unsetenv("AVSYNC_STATE_DIR");
        for (const auto& [key, value] : this->values) ::setenv(key.c_str(), value.c_str(), 1);
    }
    ~Environment()
    {
        for (const auto& [key, value] : values) ::unsetenv(key.c_str());
    }
    std::map<std::string, std::string> values;
};

std::string refused(std::map<std::string, std::string> values)
{
    const Environment environment(std::move(values));
    try {
        load_config();
    } catch (const std::exception& ex) {
        return ex.what();
    }
    return "";
}

Config accepted(std::map<std::string, std::string> values)
{
    const Environment environment(std::move(values));
    return load_config();
}

std::string temporary_directory()
{
    char name[] = "/tmp/avsync-config-XXXXXX";
    return ::mkdtemp(name);
}

} // namespace

TEST_CASE("yes/no settings: only known words")
{
    for (const char* text : {"true", "TRUE", "True", "1", "yes", "Yes", "on", "ON"}) CHECK(accepted({{"MXL_CLEANUP_ON_EXIT", text}}).mxl_cleanup_on_exit);
    for (const char* text : {"false", "False", "0", "no", "NO", "off", "Off"}) CHECK_FALSE(accepted({{"NMOS_ENABLE", text}}).nmos_enable);
    for (const char* key : {"AVSYNC_AUDIO_ENABLE", "AVSYNC_EVENT_LOG", "AVSYNC_RESULT_ENABLE", "MXL_CLEANUP_ON_EXIT", "NMOS_ENABLE", "NMOS_DNS_SD", "WEB_ENABLE"}) {
        for (const char* text : {"ture", "2", "true ", " ", "enabled"}) CHECK(refused({{key, text}}).find(key) != std::string::npos);
    }
    Config config = accepted({});
    CHECK_THROWS(apply_settings(config, {{"AVSYNC_AUDIO_ENABLE", "maybe"}}, nullptr));
    CHECK(config.audio_enable);
    apply_settings(config, {{"AVSYNC_AUDIO_ENABLE", false}}, nullptr);
    CHECK_FALSE(config.audio_enable);
}

TEST_CASE("log level")
{
    CHECK(accepted({{"LOG_LEVEL", "WARN"}}).log_level == "warn");
    CHECK(refused({{"LOG_LEVEL", "verbose"}}).find("LOG_LEVEL") != std::string::npos);
    Config config = accepted({});
    CHECK_THROWS(apply_settings(config, {{"LOG_LEVEL", "loud"}}, nullptr));
}

TEST_CASE("an empty value means not set")
{
    const Config config = accepted({{"NMOS_ENABLE", ""}, {"WEB_PORT", ""}, {"MXL_OUTPUT_DOMAIN_ID", ""}, {"MXL_OUTPUT_DOMAIN_DIR", ""},
        {"LOG_LEVEL", ""}, {"STATE_DIR", ""}, {"AVSYNC_STATE_DIR", ""}, {"NMOS_SEED", "seed"}});
    const Config plain = accepted({{"NMOS_SEED", "seed"}});
    CHECK(config.nmos_enable);
    CHECK(config.web_port == 8180);
    CHECK(config.mxl_output_domain_id == plain.mxl_output_domain_id);
    CHECK_FALSE(config.mxl_output_domain_id_given);
    CHECK(config.mxl_output_domain_dir == plain.mxl_output_domain_dir);
    CHECK(config.state_dir == "/config");
    CHECK(config.from_env.count("NMOS_ENABLE") == 0);
    // The ids are made from HOST_ID, so set but empty stays what it was.
    CHECK(accepted({{"HOST_ID", ""}}).seed() == "localhost-avsync");
}

TEST_CASE("STATE_DIR is a second name")
{
    CHECK(accepted({{"STATE_DIR", "/a"}}).state_dir == "/a");
    CHECK(accepted({{"AVSYNC_STATE_DIR", "/a"}}).state_dir == "/a");
    CHECK(accepted({{"AVSYNC_STATE_DIR", "/a"}, {"STATE_DIR", "/a"}}).state_dir == "/a");
    CHECK(accepted({{"AVSYNC_STATE_DIR", ""}, {"STATE_DIR", "/a"}}).state_dir == "/a");
    const std::string error = refused({{"AVSYNC_STATE_DIR", "/a"}, {"STATE_DIR", "/b"}});
    CHECK(error.find("AVSYNC_STATE_DIR") != std::string::npos);
    // config.json is read there too.
    const std::string dir = temporary_directory();
    std::ofstream(dir + "/config.json") << R"({"WEB_PORT":"9999","LOG_LEVEL":""})";
    CHECK(accepted({{"STATE_DIR", dir}}).web_port == 9999);
    std::filesystem::remove(dir + "/config.json");
    std::filesystem::remove(dir);
}

TEST_CASE("the output domain id in lower case, the directory as before")
{
    const Config config = accepted({{"MXL_OUTPUT_DOMAIN_ID", "ABCDEF01-2345-4789-8ABC-DEF012345678"}, {"MXL_DOMAIN_SCAN_PATH", "/x"}});
    CHECK(config.mxl_output_domain_id == "abcdef01-2345-4789-8abc-def012345678");
    CHECK(config.mxl_output_domain_id_given);
    CHECK(config.mxl_output_domain_dir == "/x/avsync-ABCDEF01");
}

TEST_CASE("senders.json")
{
    const std::string dir = temporary_directory();
    const std::string file = dir + "/senders.json";
    CHECK(load_senders(dir)); // no file: all on
    CHECK(sender_enabled(SenderPort::video));
    CHECK(set_sender_enabled(SenderPort::audio, false));
    CHECK_FALSE(set_sender_enabled(SenderPort::audio, false));
    CHECK(save_senders(dir));
    CHECK(set_sender_enabled(SenderPort::audio, true));
    CHECK(load_senders(dir));
    CHECK_FALSE(sender_enabled(SenderPort::audio));
    CHECK(sender_enabled(SenderPort::result));
    for (const char* text : {"", "{", "[]", "null"}) {
        std::ofstream(file, std::ios::trunc) << text;
        CHECK_FALSE(load_senders(dir));
        CHECK(sender_enabled(SenderPort::audio));
    }
    std::ofstream(file, std::ios::trunc) << R"({"audio":"no","video":false})";
    CHECK(load_senders(dir));
    CHECK(sender_enabled(SenderPort::audio));
    CHECK_FALSE(sender_enabled(SenderPort::video));
    // A write that fails leaves the old file.
    std::filesystem::create_directory(file + ".tmp");
    CHECK_FALSE(save_senders(dir));
    CHECK(load_senders(dir));
    CHECK_FALSE(sender_enabled(SenderPort::video));
    std::filesystem::remove(file + ".tmp");
    std::filesystem::remove(file);
    std::filesystem::remove(dir);
}

TEST_CASE("routes.json")
{
    const std::string dir = temporary_directory();
    const std::string file = dir + "/routes.json";
    const NmosInputRoute video{true, "22222222-2222-4222-8222-222222222222", "33333333-3333-4333-8333-333333333333", ""};
    const NmosInputRoute audio{false, "", "44444444-4444-4444-8444-444444444444", "55555555-5555-4555-8555-555555555555"};
    CHECK(load_routes(dir)); // no file: both off
    CHECK(get_input_route(true) == NmosInputRoute{});
    CHECK(set_input_route(true, video));
    CHECK_FALSE(set_input_route(true, video));
    CHECK(set_input_route(false, audio));
    CHECK(save_routes(dir));
    set_input_route(true, {});
    set_input_route(false, {});
    CHECK(load_routes(dir));
    CHECK(get_input_route(true) == video);
    CHECK(get_input_route(false) == audio);
    // One connection that cannot be used does not take the other one with it.
    std::ofstream(file, std::ios::trunc) << R"({"video":{"enable":true,"domain_id":"","flow_id":"33333333-3333-4333-8333-33333333333Z","sender_id":""},)"
                                         << R"("audio":{"enable":true,"domain_id":"","flow_id":"AAAAAAAA-3333-4333-8333-333333333333","sender_id":""}})";
    CHECK_FALSE(load_routes(dir));
    CHECK(get_input_route(true) == NmosInputRoute{});
    CHECK(get_input_route(false).flow_id == "aaaaaaaa-3333-4333-8333-333333333333");
    for (const char* text : {"", "{", "[]", R"({"video":1})", R"({"video":{"enable":true}})", R"({"video":{"enable":"yes","domain_id":"","flow_id":"","sender_id":""}})"}) {
        std::ofstream(file, std::ios::trunc) << text;
        CHECK_FALSE(load_routes(dir));
        CHECK(get_input_route(true) == NmosInputRoute{});
    }
    std::filesystem::remove(file);
    std::filesystem::remove(dir);
}

TEST_CASE("a state file that is a directory, or the file of something else")
{
    const std::string dir = temporary_directory();
    for (const char* name : {"/senders.json", "/routes.json"}) {
        std::filesystem::create_directory(dir + name);
    }
    CHECK_FALSE(load_senders(dir));
    CHECK(sender_enabled(SenderPort::video));
    CHECK_FALSE(load_routes(dir));
    CHECK(get_input_route(true) == NmosInputRoute{});
    for (const char* name : {"/senders.json", "/routes.json"}) {
        std::filesystem::remove(dir + name);
    }
    std::ofstream(dir + "/routes.json") << R"({"routes":[]})";
    CHECK_FALSE(load_routes(dir));
    std::filesystem::remove(dir + "/routes.json");
    std::filesystem::remove(dir);
}

TEST_CASE("the addresses of the host")
{
    for (const auto& item : host_addresses()) {
        CHECK(item.address.rfind("127.", 0) != 0);
        CHECK(item.address.rfind("169.254.", 0) != 0);
        CHECK_FALSE(item.interface.empty());
    }
}
