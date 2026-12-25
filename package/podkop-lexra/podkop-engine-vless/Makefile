# SPDX-License-Identifier: GPL-3.0-or-later
# podkop-engine-vless: Ultra-lightweight VLESS-client-only build of podkop-engine
# (sing-box 1.14.10-pdk-r34) optimized for Lexra RLX5281 (64 MiB RAM / 16 MiB flash).

include $(TOPDIR)/rules.mk

PKG_NAME:=podkop-engine-vless
PKG_VERSION:=1.14.10
PKG_RELEASE:=34

PKG_SOURCE:=sing-box-$(PKG_VERSION).tar.gz
PKG_SOURCE_URL:=https://codeload.github.com/SagerNet/sing-box/tar.gz/v$(PKG_VERSION)?
PKG_HASH:=c7c296e8fd4dea034a05faf1e6b745bf7fb3575558fdf8c76924e9113a8b7056
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)/sing-box-$(PKG_VERSION)

PKG_LICENSE:=GPL-3.0-or-later
PKG_LICENSE_FILES:=LICENSE
PKG_MAINTAINER:=podkop-lexra

PKG_BUILD_PARALLEL:=1
PKG_BUILD_FLAGS:=no-mips16
RSTRIP:=:
STRIP:=:

GO_PKG:=github.com/sagernet/sing-box
GO_PKG_TAGS:=with_utls,with_clash_api,podkop_slim,podkop_vless,badlinkname,tfogo_checklinkname0
GO_PKG_LDFLAGS:=-s -w -buildid= -checklinkname=0 -X $(GO_PKG)/constant.Version=$(PKG_VERSION)-pdk-r$(PKG_RELEASE)-vless -X runtime.godebugDefault=multipathtcp=0,tlssha1=1

include $(INCLUDE_DIR)/package.mk

define Package/podkop-engine-vless
  SECTION:=net
  CATEGORY:=Network
  TITLE:=VLESS-client-only podkop-engine (sing-box) for Lexra RLX5281
  URL:=https://github.com/podkop-net/podkop-engine
  DEPENDS:=+ca-bundle
  USERID:=sing-box=5566:sing-box=5566
  PROVIDES:=sing-box
  CONFLICTS:=sing-box sing-box-tiny podkop-engine podkop-engine-full
endef

define Package/podkop-engine-vless/description
  Ultra-lightweight VLESS-client-only build of podkop-engine (sing-box 1.14.10-pdk-r34)
  for Lexra RLX5281 routers (64 MiB RAM, 16 MiB flash, no hardware AES).
  Strips all proxy servers, QUIC/Hysteria2/TUIC, Shadowsocks, Trojan, SOCKS, HTTP,
  Mixed inbound, TLS/REALITY servers, and 80+ unused CLI commands (gRPC/protobuf/runewidth).
  Keeps podkop-engine DNS/FakeIP/ubus-fallback, Xray 26.9+ REALITY/Vision/XHTTP,
  uTLS with ChaCha20-Poly1305 priority on non-AES CPUs, and Clash API for LuCI.
endef

define Package/podkop-engine-vless/conffiles
/etc/config/sing-box
/etc/sing-box/
endef

define Build/Compile
	( cd $(PKG_BUILD_DIR); 	  CGO_ENABLED=0 GOOS=linux GOARCH=mips GOMIPS=softfloat 	  GOMODCACHE="/home/box/go/pkg/mod" 	  GOCACHE="$(PKG_BUILD_DIR)/.gocache" 	  $(STAGING_DIR_HOSTPKG)/lib/go-1.27/bin/go build 	    -trimpath 	    -tags "$(GO_PKG_TAGS)" 	    -ldflags="$(GO_PKG_LDFLAGS)" 	    -o $(PKG_BUILD_DIR)/sing-box 	    ./cmd/sing-box )
endef

define Package/podkop-engine-vless/install
	$(INSTALL_DIR) $(1)/usr/bin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/sing-box $(1)/usr/bin/sing-box

	$(INSTALL_DIR) $(1)/etc/sing-box
	$(INSTALL_DATA) ./files/config.json $(1)/etc/sing-box/config.json

	$(INSTALL_DIR) $(1)/etc/config/
	$(INSTALL_CONF) ./files/sing-box.conf $(1)/etc/config/sing-box
	$(INSTALL_DIR) $(1)/etc/init.d/
	$(INSTALL_BIN) ./files/sing-box.init $(1)/etc/init.d/sing-box
	$(INSTALL_BIN) ./files/podkop-engine.init $(1)/etc/init.d/podkop-engine
	$(INSTALL_DIR) $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/podkop-engine.uci-defaults $(1)/etc/uci-defaults/99-podkop-engine
	$(INSTALL_DIR) $(1)/usr/libexec/podkop-engine
	$(INSTALL_BIN) ./files/lists-recovered $(1)/usr/libexec/podkop-engine/lists-recovered
	$(INSTALL_BIN) ./files/failsafe $(1)/usr/libexec/podkop-engine/failsafe
endef

$(eval $(call BuildPackage,podkop-engine-vless))
