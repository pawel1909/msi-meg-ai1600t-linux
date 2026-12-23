CC ?= cc
PREFIX ?= /usr
SYSCONFDIR ?= /etc
STATE_DIR ?= /var/lib/psud
BUILD_DIR ?= build

VERSION := 1.9.0
SONAME := libpsu.so.1
LIBRARY := $(BUILD_DIR)/libpsu.so.$(VERSION)

WARNINGS := -Wall -Wextra -Werror -pedantic
CFLAGS ?= -O2
override CFLAGS += -std=c17 $(WARNINGS)
CPPFLAGS += -Iinclude -Isrc $(shell pkg-config --cflags libusb-1.0 sqlite3) \
	-DPSUD_VERSION='"$(VERSION)"' -DLIBPSU_VERSION='"$(VERSION)"' 
USB_LIBS := $(shell pkg-config --libs libusb-1.0)
SQLITE_LIBS := $(shell pkg-config --libs sqlite3)
THREAD_LIBS := -pthread
MATH_LIBS := -lm

.PHONY: all clean test test-integration check-ndebug check-asan install uninstall

LIB_OBJS := $(BUILD_DIR)/psu.o $(BUILD_DIR)/transport_usb.o \
	$(BUILD_DIR)/transport_replay.o $(BUILD_DIR)/psu_model.o \
	$(BUILD_DIR)/psu_validate.o
# Rules (also used by psuctl), event engine, events table storage.
EVENT_OBJS := $(BUILD_DIR)/rules.o $(BUILD_DIR)/events.o $(BUILD_DIR)/db_events.o
# Sessions (module, endpoints, JSON reader for POST bodies from tools/).
SESSION_OBJS := $(BUILD_DIR)/sessions.o $(BUILD_DIR)/api_sessions.o \
	$(BUILD_DIR)/json_reader.o
# psud modules shared with the tests.
API_OBJS := $(BUILD_DIR)/api.o $(BUILD_DIR)/api_health.o $(BUILD_DIR)/api_diag.o \
	$(BUILD_DIR)/api_aggregate.o $(BUILD_DIR)/api_export.o \
	$(BUILD_DIR)/http.o $(BUILD_DIR)/json_out.o \
	$(BUILD_DIR)/capture.o $(BUILD_DIR)/db_migrate.o \
	$(BUILD_DIR)/aggregate.o $(BUILD_DIR)/db_retention.o \
	$(BUILD_DIR)/analytics.o $(BUILD_DIR)/api_analytics.o \
	$(BUILD_DIR)/api_events.o $(EVENT_OBJS) $(SESSION_OBJS)
DB_OBJS := $(BUILD_DIR)/db.o $(BUILD_DIR)/db_migrate.o $(BUILD_DIR)/energy.o \
	$(BUILD_DIR)/json_out.o $(BUILD_DIR)/capture.o \
	$(BUILD_DIR)/aggregate.o $(BUILD_DIR)/db_retention.o $(EVENT_OBJS)
PSUD_OBJS := $(BUILD_DIR)/psud.o $(BUILD_DIR)/db.o $(BUILD_DIR)/api.o \
	$(BUILD_DIR)/api_health.o $(BUILD_DIR)/api_diag.o \
	$(BUILD_DIR)/energy.o $(BUILD_DIR)/http.o $(BUILD_DIR)/json_out.o \
	$(BUILD_DIR)/ring.o $(BUILD_DIR)/stats.o $(BUILD_DIR)/capture.o \
	$(BUILD_DIR)/db_migrate.o $(BUILD_DIR)/api_aggregate.o \
	$(BUILD_DIR)/api_export.o $(BUILD_DIR)/aggregate.o $(BUILD_DIR)/db_retention.o \
	$(BUILD_DIR)/analytics.o $(BUILD_DIR)/api_analytics.o \
	$(BUILD_DIR)/api_events.o $(EVENT_OBJS) $(SESSION_OBJS) \
	$(BUILD_DIR)/config.o $(BUILD_DIR)/sd_notify.o
# The Makefile is a dependency of every object, so a VERSION change rebuilds
# everything (otherwise a stale psu.o keeps the previous version string).
LIB_HEADERS := Makefile include/psu.h src/psu_internal.h src/psu_transport.h \
	src/psu_model.h src/psu_validate.h
PSUD_HEADERS := Makefile include/psu.h src/api.h src/api_internal.h src/capture.h src/db.h \
	src/db_migrate.h src/energy.h src/http.h src/json_out.h src/ring.h \
	src/stats.h src/aggregate.h src/db_retention.h src/analytics.h \
	src/rules.h src/events.h src/db_events.h src/sessions.h tools/json_reader.h \
	src/config.h src/sd_notify.h
UNIT_TESTS := test_decode test_energy test_db_energy test_api_energy \
	test_validate test_replay test_ring test_db_quality test_api_compat \
	test_capture test_api_health test_json_reader test_aggregate \
	test_api_aggregate test_analytics test_api_analytics \
	test_rules test_events test_db_events test_api_events \
	test_sessions test_api_sessions test_config

all: $(LIBRARY) $(BUILD_DIR)/libpsu.so $(BUILD_DIR)/psud $(BUILD_DIR)/psuctl

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# Obiekty biblioteki (PIC).
$(BUILD_DIR)/psu.o $(BUILD_DIR)/transport_usb.o $(BUILD_DIR)/transport_replay.o \
$(BUILD_DIR)/psu_model.o $(BUILD_DIR)/psu_validate.o: $(BUILD_DIR)/%.o: src/%.c $(LIB_HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -c $< -o $@

$(LIBRARY): $(LIB_OBJS)
	$(CC) $(LDFLAGS) -shared -Wl,-soname,$(SONAME) $^ $(USB_LIBS) $(MATH_LIBS) -o $@
	ln -sfn $(notdir $@) $(BUILD_DIR)/$(SONAME)

$(BUILD_DIR)/libpsu.so: $(LIBRARY)
	ln -sfn $(notdir $(LIBRARY)) $@

# Obiekty psud.
$(BUILD_DIR)/psud.o $(BUILD_DIR)/db.o $(BUILD_DIR)/api.o $(BUILD_DIR)/energy.o \
$(BUILD_DIR)/api_health.o $(BUILD_DIR)/api_diag.o \
$(BUILD_DIR)/api_aggregate.o $(BUILD_DIR)/api_export.o \
$(BUILD_DIR)/aggregate.o $(BUILD_DIR)/db_retention.o \
$(BUILD_DIR)/analytics.o $(BUILD_DIR)/api_analytics.o \
$(BUILD_DIR)/api_events.o $(BUILD_DIR)/events.o $(BUILD_DIR)/db_events.o \
$(BUILD_DIR)/http.o $(BUILD_DIR)/json_out.o $(BUILD_DIR)/ring.o \
$(BUILD_DIR)/stats.o $(BUILD_DIR)/capture.o $(BUILD_DIR)/db_migrate.o \
$(BUILD_DIR)/sessions.o $(BUILD_DIR)/api_sessions.o \
$(BUILD_DIR)/config.o $(BUILD_DIR)/sd_notify.o: $(BUILD_DIR)/%.o: src/%.c $(PSUD_HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) -Itools $(CFLAGS) $(THREAD_LIBS) -c $< -o $@

$(BUILD_DIR)/psud: $(PSUD_OBJS) $(BUILD_DIR)/libpsu.so
	$(CC) $(CFLAGS) $(LDFLAGS) $(PSUD_OBJS) \
		-L$(BUILD_DIR) -lpsu $(SQLITE_LIBS) $(THREAD_LIBS) \
		$(MATH_LIBS) -Wl,-rpath,'$$ORIGIN' -o $@

# Rule parser without dependencies (psud and psuctl).
$(BUILD_DIR)/rules.o: src/rules.c src/rules.h include/psu.h Makefile | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

# psuctl: HTTP API client, no libusb and no SQLite.
PSUCTL_OBJS := $(BUILD_DIR)/psuctl.o $(BUILD_DIR)/json_reader.o $(BUILD_DIR)/rules.o
$(BUILD_DIR)/psuctl.o $(BUILD_DIR)/json_reader.o: $(BUILD_DIR)/%.o: tools/%.c tools/json_reader.h src/rules.h Makefile | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/psuctl: $(PSUCTL_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) $(PSUCTL_OBJS) $(MATH_LIBS) -o $@

# Unit tests.
$(BUILD_DIR)/test_%.o: tests/test_%.c tests/test_harness.h $(LIB_HEADERS) $(PSUD_HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) -Itools $(CFLAGS) $(THREAD_LIBS) -c $< -o $@

TEST_LINK = $(CC) $(CFLAGS) $(LDFLAGS) $^ -L$(BUILD_DIR) -lpsu $(SQLITE_LIBS) \
	$(THREAD_LIBS) $(MATH_LIBS) -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD_DIR)/test_decode: $(BUILD_DIR)/test_decode.o | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_validate: $(BUILD_DIR)/test_validate.o | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

# test_replay needs internal functions, so it links the objects statically.
$(BUILD_DIR)/test_replay: $(BUILD_DIR)/test_replay.o $(LIB_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) $^ $(USB_LIBS) $(MATH_LIBS) -o $@

$(BUILD_DIR)/test_energy: $(BUILD_DIR)/test_energy.o $(BUILD_DIR)/energy.o
	$(CC) $(CFLAGS) $(LDFLAGS) $^ $(MATH_LIBS) -o $@

$(BUILD_DIR)/test_ring: $(BUILD_DIR)/test_ring.o $(BUILD_DIR)/ring.o
	$(CC) $(CFLAGS) $(LDFLAGS) $^ -o $@

$(BUILD_DIR)/test_db_energy: $(BUILD_DIR)/test_db_energy.o $(DB_OBJS) | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_db_quality: $(BUILD_DIR)/test_db_quality.o $(DB_OBJS) | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_aggregate: $(BUILD_DIR)/test_aggregate.o $(DB_OBJS) | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_api_aggregate: $(BUILD_DIR)/test_api_aggregate.o $(API_OBJS) $(BUILD_DIR)/db.o $(BUILD_DIR)/energy.o | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_analytics: $(BUILD_DIR)/test_analytics.o $(DB_OBJS) $(BUILD_DIR)/analytics.o | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_api_analytics: $(BUILD_DIR)/test_api_analytics.o $(API_OBJS) $(BUILD_DIR)/db.o $(BUILD_DIR)/energy.o | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_rules: $(BUILD_DIR)/test_rules.o $(BUILD_DIR)/rules.o
	$(CC) $(CFLAGS) $(LDFLAGS) $^ $(MATH_LIBS) -o $@

$(BUILD_DIR)/test_events: $(BUILD_DIR)/test_events.o $(BUILD_DIR)/rules.o $(BUILD_DIR)/events.o
	$(CC) $(CFLAGS) $(LDFLAGS) $^ $(MATH_LIBS) -o $@

$(BUILD_DIR)/test_db_events: $(BUILD_DIR)/test_db_events.o $(DB_OBJS) | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_api_events: $(BUILD_DIR)/test_api_events.o $(API_OBJS) $(BUILD_DIR)/db.o $(BUILD_DIR)/energy.o | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_sessions: $(BUILD_DIR)/test_sessions.o $(DB_OBJS) $(BUILD_DIR)/analytics.o $(BUILD_DIR)/sessions.o $(BUILD_DIR)/json_reader.o | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_api_sessions: $(BUILD_DIR)/test_api_sessions.o $(API_OBJS) $(BUILD_DIR)/db.o $(BUILD_DIR)/energy.o | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

# /etc/psud.conf parser, time zone, sd_notify.
$(BUILD_DIR)/test_config: $(BUILD_DIR)/test_config.o $(BUILD_DIR)/config.o $(BUILD_DIR)/sd_notify.o
	$(CC) $(CFLAGS) $(LDFLAGS) $^ -o $@

$(BUILD_DIR)/test_capture: $(BUILD_DIR)/test_capture.o $(BUILD_DIR)/capture.o $(BUILD_DIR)/json_out.o | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_api_energy: $(BUILD_DIR)/test_api_energy.o $(API_OBJS) | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_api_compat: $(BUILD_DIR)/test_api_compat.o $(API_OBJS) | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_api_health: $(BUILD_DIR)/test_api_health.o $(API_OBJS) | $(BUILD_DIR)/libpsu.so
	$(TEST_LINK)

$(BUILD_DIR)/test_json_reader.o: tests/test_json_reader.c tools/json_reader.h tests/test_harness.h Makefile | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) -Itools $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/test_json_reader: $(BUILD_DIR)/test_json_reader.o $(BUILD_DIR)/json_reader.o
	$(CC) $(CFLAGS) $(LDFLAGS) $^ -o $@

test: $(addprefix $(BUILD_DIR)/,$(UNIT_TESTS))
	@set -e; for t in $(UNIT_TESTS); do \
		echo "== $$t"; (cd tests && ../$(BUILD_DIR)/$$t); \
	done

# Integration tests: run psud in simulation mode on a test port
# (require python3; never touch USB or /var/lib/psud).
test-integration: all
	sh tests/integration/run-all.sh $(BUILD_DIR)

# -DNDEBUG variant in a separate directory: tests must not depend on assert().
check-ndebug:
	$(MAKE) BUILD_DIR=build-ndebug CFLAGS='-O2 -DNDEBUG' all test

# Wariant z AddressSanitizer i UndefinedBehaviorSanitizer w osobnym katalogu.
check-asan:
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
	UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
	$(MAKE) BUILD_DIR=build-asan \
		CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all' \
		LDFLAGS='-fsanitize=address,undefined' all test

install: all
	install -Dm755 $(LIBRARY) $(DESTDIR)$(PREFIX)/lib/$(notdir $(LIBRARY))
	ln -sfn $(notdir $(LIBRARY)) $(DESTDIR)$(PREFIX)/lib/$(SONAME)
	ln -sfn $(SONAME) $(DESTDIR)$(PREFIX)/lib/libpsu.so
	install -Dm644 include/psu.h $(DESTDIR)$(PREFIX)/include/psu.h
	install -Dm755 $(BUILD_DIR)/psud $(DESTDIR)$(PREFIX)/bin/psud
	install -Dm755 $(BUILD_DIR)/psuctl $(DESTDIR)$(PREFIX)/bin/psuctl
	install -Dm644 packaging/systemd/psud.service $(DESTDIR)$(PREFIX)/lib/systemd/system/psud.service
	install -Dm644 packaging/udev/99-msi-psu.rules $(DESTDIR)$(PREFIX)/lib/udev/rules.d/99-msi-psu.rules
	install -Dm644 packaging/sysusers/psud.conf $(DESTDIR)$(PREFIX)/lib/sysusers.d/psud.conf
	# An existing configuration file is never overwritten.
	[ -e $(DESTDIR)$(SYSCONFDIR)/psud.conf ] || \
		install -Dm644 config/psud.conf $(DESTDIR)$(SYSCONFDIR)/psud.conf
	install -Dm644 config/rules.conf $(DESTDIR)$(PREFIX)/share/psud/rules.conf.example
	install -Dm644 config/psud.conf $(DESTDIR)$(PREFIX)/share/psud/psud.conf.example

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/lib/libpsu.so $(DESTDIR)$(PREFIX)/lib/$(SONAME)
	rm -f $(DESTDIR)$(PREFIX)/lib/$(notdir $(LIBRARY))
	rm -f $(DESTDIR)$(PREFIX)/include/psu.h $(DESTDIR)$(PREFIX)/bin/psud
	rm -f $(DESTDIR)$(PREFIX)/bin/psuctl
	rm -f $(DESTDIR)$(PREFIX)/lib/systemd/system/psud.service
	rm -f $(DESTDIR)$(PREFIX)/lib/udev/rules.d/99-msi-psu.rules
	rm -f $(DESTDIR)$(PREFIX)/lib/sysusers.d/psud.conf
	rm -f $(DESTDIR)$(PREFIX)/share/psud/rules.conf.example
	rm -f $(DESTDIR)$(PREFIX)/share/psud/psud.conf.example
	-rmdir $(DESTDIR)$(PREFIX)/share/psud 2>/dev/null

clean:
	rm -rf build build-ndebug build-asan $(BUILD_DIR)
