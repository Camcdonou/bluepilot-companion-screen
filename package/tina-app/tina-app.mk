TINA_APP_VERSION = 1
TINA_APP_SITE = $(BR2_EXTERNAL_TINA_PATH)/app
TINA_APP_SITE_METHOD = local
TINA_APP_DEPENDENCIES = libdrm host-pkgconf dbus libsodium openssl zlib

# shot.cpp is left out: it is for checking pictures without a screen
TINA_APP_SOURCES = main.cpp screen.cpp panel.cpp alerts.cpp road.cpp canvas.cpp drive.cpp history.cpp settings.cpp updates.cpp setup.cpp status.cpp flags.cpp views.cpp waking.cpp simple.cpp map.cpp area.cpp live.cpp link.cpp bp_crypto.cpp bp_ble.cpp bp_rfcomm.cpp reverse.cpp lanes.cpp orders.cpp menu.cpp comma.cpp

# -fno-finite-math-only: a reading that isn't known is NAN, and without it the compiler takes every number for a real one
TINA_APP_CXXFLAGS = $(TARGET_CXXFLAGS) -std=c++20 -O3 -ffast-math -fno-finite-math-only -DBP_BLE_ENABLED -Wall -Wextra

define TINA_APP_BUILD_CMDS
	cd $(@D) && \
		APP_CFLAGS="$$($(PKG_CONFIG_HOST_BINARY) --cflags libdrm dbus-1 libsodium libcrypto zlib)" && \
		APP_LIBS="$$($(PKG_CONFIG_HOST_BINARY) --libs libdrm dbus-1 libsodium libcrypto zlib)" && \
		printf '%s\n' $(TINA_APP_SOURCES) | xargs -n 1 -P $$(nproc) sh -c \
			'$(TARGET_CXX) $(TINA_APP_CXXFLAGS) $$1 -c "$$2" -o "$$2.o"' _ "$$APP_CFLAGS" && \
		$(TARGET_CXX) $(TINA_APP_CXXFLAGS) -o tina $(addsuffix .o,$(TINA_APP_SOURCES)) $$APP_LIBS $(TARGET_LDFLAGS) -lpthread
endef

define TINA_APP_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/tina $(TARGET_DIR)/usr/share/tina/tina
	$(INSTALL) -D -m 0644 $(@D)/assets.bin $(TARGET_DIR)/usr/share/tina/assets.bin
	$(INSTALL) -D -m 0644 $(@D)/fonts/bold.ttf $(TARGET_DIR)/usr/share/tina/fonts/bold.ttf
	$(INSTALL) -D -m 0644 $(@D)/fonts/regular.ttf $(TARGET_DIR)/usr/share/tina/fonts/regular.ttf
endef

$(eval $(generic-package))
