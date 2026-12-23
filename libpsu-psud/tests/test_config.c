/*
 * /etc/psud.conf parser (key = value + PSUD_OPTIONS), time
 * zone and the minimal sd_notify.
 */
#define _GNU_SOURCE

#include "config.h"
#include "sd_notify.h"
#include "test_harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static config_file_t config;
static char error[CONFIG_MESSAGE_SIZE];

static int parse(const char *text)
{
    return config_parse_text(&config, text, strlen(text), error, sizeof(error));
}

static const config_entry_t *entry(const char *key)
{
    size_t index;

    for (index = 0u; index < config.entry_count; ++index) {
        if (strcmp(config.entries[index].key, key) == 0) {
            return &config.entries[index];
        }
    }
    return NULL;
}

static void test_legacy_format(void)
{
    /* Exactly the file installed by versions 1.0-1.8. */
    TEST_CHECK(parse("PSUD_OPTIONS=\"--database /var/lib/psud/telemetry.db --sample-ms 1000 "
                     "--flush-seconds 60 --listen 127.0.0.1 --port 9187\"\n\n"
                     "# Opcje dodane w 1.3.0\n#   --usb-drain\n") == CONFIG_LOADED);
    TEST_CHECK(config.has_options);
    TEST_CHECK(config.options_line == 1u);
    TEST_CHECK(config.option_count == 10u);
    TEST_CHECK(strcmp(config.option_tokens[0], "--database") == 0);
    TEST_CHECK(strcmp(config.option_tokens[9], "9187") == 0);
    TEST_CHECK(config.entry_count == 0u);

    /* No quotes, with tabs and multiple spaces. */
    TEST_CHECK(parse("PSUD_OPTIONS=--sample-ms\t500   --usb-retry\n") == CONFIG_LOADED);
    TEST_CHECK(config.option_count == 3u);
    TEST_CHECK(strcmp(config.option_tokens[2], "--usb-retry") == 0);

    /* Empty value = no options. */
    TEST_CHECK(parse("PSUD_OPTIONS=\"\"\n") == CONFIG_LOADED);
    TEST_CHECK(config.has_options && config.option_count == 0u);

    /* Single quote and \r\n (file edited on Windows). */
    TEST_CHECK(parse("PSUD_OPTIONS='--port 9188'\r\n") == CONFIG_LOADED);
    TEST_CHECK(config.option_count == 2u && strcmp(config.option_tokens[1], "9188") == 0);

    TEST_CHECK(parse("PSUD_OPTIONS=\"--port 1\"\nPSUD_OPTIONS=\"--port 2\"\n") ==
               CONFIG_INVALID);
    TEST_CHECK(strstr(error, "line 2") != NULL);
}

static void test_keys(void)
{
    TEST_CHECK(parse("# comment\n; also a comment\n"
                     "sample_ms = 500\n"
                     "  flush_seconds=120  \n"
                     "timezone = \"Europe/Warsaw\"\n"
                     "api_read_only = yes   # comment at the end\n"
                     "database = /srv/psu#1/telemetry.db\n"
                     "rules = '/etc/psud.d/my rules.conf'  # space in the path\n") ==
               CONFIG_LOADED);
    TEST_CHECK(config.entry_count == 6u);
    TEST_CHECK(strcmp(entry("sample_ms")->value, "500") == 0);
    TEST_CHECK(entry("sample_ms")->line == 3u);
    TEST_CHECK(strcmp(entry("sample_ms")->definition->option, "--sample-ms") == 0);
    TEST_CHECK(strcmp(entry("flush_seconds")->value, "120") == 0);
    TEST_CHECK(strcmp(entry("timezone")->value, "Europe/Warsaw") == 0);
    TEST_CHECK(strcmp(entry("api_read_only")->value, "yes") == 0);
    /* '#' without a space in front of it is not a comment. */
    TEST_CHECK(strcmp(entry("database")->value, "/srv/psu#1/telemetry.db") == 0);
    TEST_CHECK(strcmp(entry("rules")->value, "/etc/psud.d/my rules.conf") == 0);
    TEST_CHECK(!config.has_options);

    /* Escapes inside "...". */
    TEST_CHECK(parse("database = \"/a\\\"b\\\\c\"\n") == CONFIG_LOADED);
    TEST_CHECK(strcmp(entry("database")->value, "/a\"b\\c") == 0);
}

static void test_errors(void)
{
    TEST_CHECK(parse("sampel_ms = 5\n") == CONFIG_INVALID);
    TEST_CHECK(strstr(error, "line 1") != NULL && strstr(error, "sampel_ms") != NULL);
    TEST_CHECK(parse("sample_ms = 1\nsample_ms = 2\n") == CONFIG_INVALID);
    TEST_CHECK(strstr(error, "repeated") != NULL);
    TEST_CHECK(parse("just text\n") == CONFIG_INVALID);
    TEST_CHECK(parse("port =\n") == CONFIG_INVALID);
    TEST_CHECK(parse("database = \"/tmp/x\n") == CONFIG_INVALID);
    TEST_CHECK(strstr(error, "quote") != NULL);
    TEST_CHECK(parse("database = \"/tmp/x\" extra\n") == CONFIG_INVALID);
    TEST_CHECK(parse("usb_retry = maybe\n") == CONFIG_INVALID);
    TEST_CHECK(strstr(error, "yes or no") != NULL);
    TEST_CHECK(parse("Sample_MS = 5\n") == CONFIG_INVALID);
    {
        char text[CONFIG_MAX_LINE + 40u];

        memset(text, 'x', sizeof(text));
        memcpy(text, "database = ", 11u);
        text[sizeof(text) - 2u] = '\n';
        text[sizeof(text) - 1u] = '\0';
        TEST_CHECK(parse(text) == CONFIG_INVALID);
        TEST_CHECK(strstr(error, "longer") != NULL);
    }
    {
        const char text[] = "port = 1\0\n";

        TEST_CHECK(config_parse_text(&config, text, sizeof(text) - 1u, error,
                                     sizeof(error)) == CONFIG_INVALID);
    }
}

static void test_env_names(void)
{
    /* Old EnvironmentFile files could hold other variables - a warning. */
    TEST_CHECK(parse("LANG=pl_PL.UTF-8\nPSUD_OPTIONS=\"--port 9187\"\n") == CONFIG_LOADED);
    TEST_CHECK(config.warning_count == 1u);
    TEST_CHECK(strstr(config.warnings[0], "LANG") != NULL);
}

static void test_bool_and_words(void)
{
    bool value = false;
    char text[] = "  --a  1\t--b ";
    char *tokens[4];

    TEST_CHECK(config_parse_bool("YES", &value) == 0 && value);
    TEST_CHECK(config_parse_bool("off", &value) == 0 && !value);
    TEST_CHECK(config_parse_bool("1", &value) == 0 && value);
    TEST_CHECK(config_parse_bool("2", &value) != 0);
    TEST_CHECK(config_split_words(text, tokens, 4u) == 3);
    TEST_CHECK(strcmp(tokens[0], "--a") == 0 && strcmp(tokens[2], "--b") == 0);
    {
        char many[] = "a b c d e";

        TEST_CHECK(config_split_words(many, tokens, 4u) == -1);
    }
    TEST_CHECK(config_find_key("timezone") != NULL);
    TEST_CHECK(config_find_option("--api-read-only")->kind == CONFIG_KIND_FLAG);
    TEST_CHECK(config_find_option("--simulate") == NULL);
}

static void test_timezone(void)
{
    char directory[] = "/tmp/psud-test-tz.XXXXXX";
    char path[512];
    char name[64];
    FILE *file;

    TEST_CHECK(config_timezone_name_valid("Europe/Warsaw"));
    TEST_CHECK(config_timezone_name_valid("Etc/GMT+1"));
    TEST_CHECK(config_timezone_name_valid("UTC"));
    TEST_CHECK(!config_timezone_name_valid("../../etc/passwd"));
    TEST_CHECK(!config_timezone_name_valid("/etc/localtime"));
    TEST_CHECK(!config_timezone_name_valid("Europe/"));
    TEST_CHECK(!config_timezone_name_valid("Europe Warsaw"));
    TEST_CHECK(!config_timezone_name_valid(""));

    TEST_CHECK(mkdtemp(directory) != NULL);
    (void)snprintf(path, sizeof(path), "%s/zoneinfo", directory);
    TEST_CHECK(mkdir(path, 0700) == 0);
    (void)snprintf(path, sizeof(path), "%s/zoneinfo/Europe", directory);
    TEST_CHECK(mkdir(path, 0700) == 0);
    (void)snprintf(path, sizeof(path), "%s/zoneinfo/Europe/Warsaw", directory);
    file = fopen(path, "w");
    TEST_CHECK(file != NULL);
    (void)fputs("TZif", file);
    (void)fclose(file);
    (void)snprintf(path, sizeof(path), "%s/zoneinfo", directory);
    TEST_CHECK(config_timezone_exists("Europe/Warsaw", path));
    TEST_CHECK(!config_timezone_exists("Europe/Paris", path));
    TEST_CHECK(!config_timezone_exists("Europe", path));   /* a directory, not a file */

    /* System zone name from the /etc/localtime symlink. */
    (void)snprintf(path, sizeof(path), "%s/localtime", directory);
    TEST_CHECK(symlink("/usr/share/zoneinfo/Europe/Warsaw", path) == 0);
    config_system_timezone(path, name, sizeof(name));
    TEST_CHECK(strcmp(name, "Europe/Warsaw") == 0);
    (void)unlink(path);
    TEST_CHECK(symlink("../usr/share/zoneinfo/posix/America/New_York", path) == 0);
    config_system_timezone(path, name, sizeof(name));
    TEST_CHECK(strcmp(name, "America/New_York") == 0);
    (void)unlink(path);
    file = fopen(path, "w");   /* a regular file (copy of the zone) */
    TEST_CHECK(file != NULL);
    (void)fclose(file);
    config_system_timezone(path, name, sizeof(name));
    TEST_CHECK(strcmp(name, "system-local") == 0);
    (void)unlink(path);

    (void)snprintf(path, sizeof(path), "rm -rf '%s'", directory);
    TEST_CHECK(system(path) == 0);
}

static void test_notify(void)
{
    char directory[] = "/tmp/psud-test-notify.XXXXXX";
    char socket_path[96];
    char received[256];
    struct sockaddr_un address;
    char pid_text[32];
    ssize_t length;
    int server;

    (void)unsetenv("NOTIFY_SOCKET");
    TEST_CHECK(notify_send("READY=1") == 0);
    TEST_CHECK(mkdtemp(directory) != NULL);
    (void)snprintf(socket_path, sizeof(socket_path), "%s/notify", directory);
    server = socket(AF_UNIX, SOCK_DGRAM, 0);
    TEST_CHECK(server >= 0);
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    (void)snprintf(address.sun_path, sizeof(address.sun_path), "%s", socket_path);
    TEST_CHECK(bind(server, (struct sockaddr *)&address, sizeof(address)) == 0);
    TEST_CHECK(setenv("NOTIFY_SOCKET", socket_path, 1) == 0);
    TEST_CHECK(notify_send("READY=1\nSTATUS=test") == 1);
    length = recv(server, received, sizeof(received) - 1u, 0);
    TEST_CHECK(length > 0);
    received[length] = '\0';
    TEST_CHECK(strcmp(received, "READY=1\nSTATUS=test") == 0);
    TEST_CHECK(setenv("NOTIFY_SOCKET", "relative/path", 1) == 0);
    TEST_CHECK(notify_send("READY=1") == -1);
    (void)unsetenv("NOTIFY_SOCKET");
    (void)close(server);
    (void)unlink(socket_path);
    (void)rmdir(directory);

    /* Abstract socket "@...". */
    server = socket(AF_UNIX, SOCK_DGRAM, 0);
    TEST_CHECK(server >= 0);
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    (void)snprintf(socket_path, sizeof(socket_path), "@psud-test-%ld", (long)getpid());
    memcpy(address.sun_path + 1, socket_path + 1, strlen(socket_path) - 1u);
    TEST_CHECK(bind(server, (struct sockaddr *)&address,
                    (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                                strlen(socket_path))) == 0);
    TEST_CHECK(setenv("NOTIFY_SOCKET", socket_path, 1) == 0);
    TEST_CHECK(notify_send("WATCHDOG=1") == 1);
    length = recv(server, received, sizeof(received) - 1u, 0);
    TEST_CHECK(length == 10);
    (void)unsetenv("NOTIFY_SOCKET");
    (void)close(server);

    /* WATCHDOG_USEC / WATCHDOG_PID. */
    (void)unsetenv("WATCHDOG_USEC");
    (void)unsetenv("WATCHDOG_PID");
    TEST_CHECK(notify_watchdog_usec() == 0u);
    TEST_CHECK(setenv("WATCHDOG_USEC", "30000000", 1) == 0);
    TEST_CHECK(notify_watchdog_usec() == 30000000u);
    (void)snprintf(pid_text, sizeof(pid_text), "%ld", (long)getpid());
    TEST_CHECK(setenv("WATCHDOG_PID", pid_text, 1) == 0);
    TEST_CHECK(notify_watchdog_usec() == 30000000u);
    TEST_CHECK(setenv("WATCHDOG_PID", "1", 1) == 0);
    TEST_CHECK(notify_watchdog_usec() == 0u);
    TEST_CHECK(setenv("WATCHDOG_USEC", "abc", 1) == 0);
    (void)unsetenv("WATCHDOG_PID");
    TEST_CHECK(notify_watchdog_usec() == 0u);
    (void)unsetenv("WATCHDOG_USEC");
}

static void test_load_file(void)
{
    char path[] = "/tmp/psud-test-conf.XXXXXX";
    int descriptor = mkstemp(path);
    const char text[] = "port = 9300\n";

    TEST_CHECK(descriptor >= 0);
    TEST_CHECK(write(descriptor, text, sizeof(text) - 1u) == (ssize_t)(sizeof(text) - 1u));
    (void)close(descriptor);
    TEST_CHECK(config_load_file(&config, path, error, sizeof(error)) == CONFIG_LOADED);
    TEST_CHECK(config.file_found && strcmp(entry("port")->value, "9300") == 0);
    TEST_CHECK(strcmp(config.path, path) == 0);
    (void)unlink(path);
    TEST_CHECK(config_load_file(&config, path, error, sizeof(error)) == CONFIG_FILE_MISSING);
    TEST_CHECK(!config.file_found);
}

int main(void)
{
    test_legacy_format();
    test_keys();
    test_errors();
    test_env_names();
    test_bool_and_words();
    test_timezone();
    test_notify();
    test_load_file();
    (void)printf("test_config: OK\n");
    return 0;
}
