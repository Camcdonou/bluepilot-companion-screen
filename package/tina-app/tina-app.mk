TINA_APP_VERSION = 1
TINA_APP_SITE = $(BR2_EXTERNAL_TINA_PATH)/app
TINA_APP_SITE_METHOD = local
TINA_APP_DEPENDENCIES = libdrm host-pkgconf

# shot.cpp is left out: it is for checking pictures without a screen
TINA_APP_SOURCES = main.cpp screen.cpp panel.cpp road.cpp canvas.cpp drive.cpp history.cpp settings.cpp updates.cpp setup.cpp views.cpp waking.cpp simple.cpp map.cpp area.cpp live.cpp link.cpp reverse.cpp lanes.cpp orders.cpp menu.cpp comma.cpp

# -fno-finite-math-only: a reading that isn't known is NAN, and without it the compiler takes every number for a real one
define TINA_APP_BUILD_CMDS
	cd $(@D) && $(TARGET_CXX) $(TARGET_CXXFLAGS) -std=c++20 -O3 -ffast-math -fno-finite-math-only -Wall -Wextra -o tina \
		$(TINA_APP_SOURCES) `$(PKG_CONFIG_HOST_BINARY) --cflags --libs libdrm` $(TARGET_LDFLAGS) -lpthread
endef

define TINA_APP_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/tina $(TARGET_DIR)/usr/share/tina/tina
	$(INSTALL) -D -m 0644 $(@D)/assets.bin $(TARGET_DIR)/usr/share/tina/assets.bin
	$(INSTALL) -D -m 0644 $(@D)/fonts/bold.ttf $(TARGET_DIR)/usr/share/tina/fonts/bold.ttf
	$(INSTALL) -D -m 0644 $(@D)/fonts/regular.ttf $(TARGET_DIR)/usr/share/tina/fonts/regular.ttf
endef

$(eval $(generic-package))
