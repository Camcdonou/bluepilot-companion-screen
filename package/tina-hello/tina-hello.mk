TINA_HELLO_VERSION = 1
TINA_HELLO_SITE = $(BR2_EXTERNAL_TINA_PATH)/package/tina-hello/src
TINA_HELLO_SITE_METHOD = local
TINA_HELLO_DEPENDENCIES = libdrm stb host-pkgconf

define TINA_HELLO_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -Wextra -o $(@D)/tina-hello $(@D)/hello.c \
		-I$(STAGING_DIR)/usr/include/stb `$(PKG_CONFIG_HOST_BINARY) --cflags --libs libdrm` $(TARGET_LDFLAGS) -lm
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -Wextra -o $(@D)/tina-tryboot $(@D)/tryboot.c $(TARGET_LDFLAGS)
endef

define TINA_HELLO_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/tina-hello $(TARGET_DIR)/usr/bin/tina-hello
	$(INSTALL) -D -m 0755 $(@D)/tina-tryboot $(TARGET_DIR)/usr/sbin/tina-tryboot
endef

$(eval $(generic-package))
