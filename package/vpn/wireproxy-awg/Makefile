# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk

PKG_NAME:=wireproxy-awg
PKG_VERSION:=1.0.18
PKG_RELEASE:=1

PKG_SOURCE:=$(PKG_NAME)-$(PKG_VERSION).tar.gz
PKG_SOURCE_URL:=https://codeload.github.com/artem-russkikh/wireproxy-awg/tar.gz/refs/tags/v$(PKG_VERSION)?
PKG_HASH:=8b43d73b5400e193ff145c9fbf8e6e2632a403c6d2ac1c1ff5649d37bdf7d960

PKG_LICENSE:=ISC
PKG_LICENSE_FILES:=LICENSE

PKG_BUILD_DEPENDS:=golang/host
PKG_BUILD_PARALLEL:=1
PKG_BUILD_FLAGS:=no-mips16

GO_PKG:=github.com/artem-russkikh/wireproxy-awg
GO_PKG_BUILD_PKG:=$(GO_PKG)/cmd/wireproxy
GO_PKG_LDFLAGS_X:=main.version=v$(PKG_VERSION)

include $(INCLUDE_DIR)/package.mk
include $(TOPDIR)/feeds/packages/lang/golang/golang-package.mk

define Package/wireproxy-awg
  SECTION:=net
  CATEGORY:=Network
  SUBMENU:=VPN
  TITLE:=SOCKS5 and HTTP proxy into an AmneziaWG network
  URL:=https://github.com/artem-russkikh/wireproxy-awg
  DEPENDS:=$(GO_ARCH_DEPENDS)
endef

define Package/wireproxy-awg/description
  Runs entirely in userspace: no kernel module and no network interface.
endef

define Package/wireproxy-awg/conffiles
/etc/wireproxy/wireproxy.conf
endef

define Package/wireproxy-awg/install
	$(INSTALL_DIR) $(1)/usr/bin $(1)/etc/init.d $(1)/etc/wireproxy
	$(INSTALL_BIN) $(GO_PKG_BUILD_BIN_DIR)/wireproxy $(1)/usr/bin/
	$(INSTALL_BIN) ./files/wireproxy.init $(1)/etc/init.d/wireproxy
	$(INSTALL_CONF) ./files/wireproxy.conf $(1)/etc/wireproxy/wireproxy.conf
endef

$(eval $(call GoBinPackage,wireproxy-awg))
$(eval $(call BuildPackage,wireproxy-awg))
