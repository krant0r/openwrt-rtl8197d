# SPDX-License-Identifier: GPL-2.0-or-later
include $(TOPDIR)/rules.mk

PKG_NAME:=podkop-vlessd
PKG_VERSION:=1.0.0
PKG_RELEASE:=2

PKG_LICENSE:=GPL-2.0-or-later
PKG_MAINTAINER:=podkop-lexra

PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)
PKG_BUILD_FLAGS:=no-mips16

include $(INCLUDE_DIR)/package.mk

define Package/podkop-vlessd
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Native C11 VLESS+REALITY+Vision & FakeIP DNS daemon for Lexra RLX5281
  DEPENDS:=+libpthread +zlib
  PROVIDES:=sing-box
  CONFLICTS:=sing-box sing-box-tiny podkop-engine podkop-engine-full podkop-engine-vless
endef

define Package/podkop-vlessd/description
  Ultra-lightweight pure C11 VLESS-client-only daemon for OpenWrt on Lexra RLX5281
  (64 MiB RAM, 16 MiB SPI-NOR flash, no hardware AES). Implements TLS 1.3 + XTLS-REALITY,
  xtls-rprx-vision direct raw TCP splice, podkop-engine-style FakeIP DNS (198.18.0.0/15),
  TPROXY, SOCKS5/HTTP CONNECT, and Clash-API subset for luci-app-podkop in ~60 KiB.
  Server certificates are not verified: without REALITY the link needs allowInsecure=1.
endef

define Package/podkop-vlessd/conffiles
/etc/config/sing-box
/etc/sing-box/
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)/src
	$(CP) ./src/* $(PKG_BUILD_DIR)/src/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) -Os -fno-plt -flto -ffunction-sections -fdata-sections \
		-Wall -Wextra -Werror -std=c11 \
		$(PKG_BUILD_DIR)/src/crypto.c \
		$(PKG_BUILD_DIR)/src/mlkem.c \
		$(PKG_BUILD_DIR)/src/tls_reality.c \
		$(PKG_BUILD_DIR)/src/vless.c \
		$(PKG_BUILD_DIR)/src/dns.c \
		$(PKG_BUILD_DIR)/src/config.c \
		$(PKG_BUILD_DIR)/src/clash_api.c \
		$(PKG_BUILD_DIR)/src/main.c \
		-o $(PKG_BUILD_DIR)/podkop-vlessd \
		$(TARGET_LDFLAGS) -Wl,--gc-sections -flto -lpthread -lz
endef

define Package/podkop-vlessd/install
	$(INSTALL_DIR) $(1)/usr/bin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/podkop-vlessd $(1)/usr/bin/podkop-vlessd
	ln -sf podkop-vlessd $(1)/usr/bin/sing-box

	$(INSTALL_DIR) $(1)/etc/sing-box
	$(INSTALL_DATA) ./files/config.json $(1)/etc/sing-box/config.json

	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_CONF) ./files/sing-box.conf $(1)/etc/config/sing-box

	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/sing-box.init $(1)/etc/init.d/sing-box
endef

$(eval $(call BuildPackage,podkop-vlessd))
