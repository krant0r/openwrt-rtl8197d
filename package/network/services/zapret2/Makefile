# SPDX-License-Identifier: MIT

include $(TOPDIR)/rules.mk

PKG_NAME:=zapret2
PKG_VERSION:=1.0.9
PKG_RELEASE:=1

PKG_SOURCE:=$(PKG_NAME)-$(PKG_VERSION).tar.gz
PKG_SOURCE_URL:=https://codeload.github.com/bol-van/zapret2/tar.gz/refs/tags/v$(PKG_VERSION)?
PKG_HASH:=bcd7788845f26566a011f8b900bf5d4344229ceb07e15381342868df278c366f

PKG_LICENSE:=MIT
PKG_LICENSE_FILES:=docs/LICENSE.txt

# no-mips16: the Lexra core has no MIPS16
PKG_BUILD_FLAGS:=no-mips16

include $(INCLUDE_DIR)/package.mk

ZDIR:=/opt/zapret2

define Package/zapret2
  SECTION:=net
  CATEGORY:=Network
  TITLE:=DPI bypass, nfqws2 with Lua strategies
  URL:=https://github.com/bol-van/zapret2
  DEPENDS:=+kmod-nft-queue +libnetfilter-queue +libmnl +zlib +liblua5.4 +curl
endef

define Package/zapret2/description
  The original zapret2 with its own scripts, in /opt/zapret2. It does nothing until
  NFQWS2_ENABLE=1 is set in /opt/zapret2/config.
endef

define Package/zapret2/conffiles
$(ZDIR)/config
$(ZDIR)/ipset/zapret-hosts-user.txt
$(ZDIR)/ipset/zapret-hosts-user-exclude.txt
$(ZDIR)/ipset/zapret-hosts-auto.txt
$(ZDIR)/ipset/zapret-ip-user.txt
endef

# LuaJIT has no port for MIPS-I, so this is the plain Lua. The flags go through the environment,
# because the makefiles add their own to them.
ZENV:=$(TARGET_CONFIGURE_OPTS) CFLAGS="$(TARGET_CFLAGS) $(TARGET_CPPFLAGS)" LDFLAGS="$(TARGET_LDFLAGS)"

define Build/Compile
	$(ZENV) $(MAKE) -C $(PKG_BUILD_DIR)/nfq2 nfqws2 LUA_JIT=0 LUA_VER=5.4 \
		LUA_CFLAGS="-I$(STAGING_DIR)/usr/include/lua5.4" LUA_LIB="-llua5.4"
	$(ZENV) $(MAKE) -C $(PKG_BUILD_DIR)/ip2net ip2net
	$(ZENV) $(MAKE) -C $(PKG_BUILD_DIR)/mdig mdig
endef

define Package/zapret2/install
	$(INSTALL_DIR) $(1)$(ZDIR)/nfq2 $(1)$(ZDIR)/ip2net $(1)$(ZDIR)/mdig $(1)$(ZDIR)/lua \
		$(1)$(ZDIR)/init.d/openwrt/custom.d $(1)/etc/init.d $(1)/etc/hotplug.d/iface
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/nfq2/nfqws2 $(1)$(ZDIR)/nfq2/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/ip2net/ip2net $(1)$(ZDIR)/ip2net/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/mdig/mdig $(1)$(ZDIR)/mdig/
	$(CP) $(PKG_BUILD_DIR)/{common,files,ipset,blockcheck2.d} $(1)$(ZDIR)/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/lua/*.lua $(1)$(ZDIR)/lua/
	rm $(1)$(ZDIR)/lua/zapret-tests.lua
	$(CP) $(PKG_BUILD_DIR)/init.d/custom.d.examples.linux $(1)$(ZDIR)/init.d/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/blockcheck2.sh $(1)$(ZDIR)/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/config.default $(1)$(ZDIR)/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/config.default $(1)$(ZDIR)/config
	touch $(1)$(ZDIR)/ipset/zapret-hosts-user.txt $(1)$(ZDIR)/ipset/zapret-ip-user.txt
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/ipset/zapret-hosts-user-exclude.txt.default $(1)$(ZDIR)/ipset/zapret-hosts-user-exclude.txt
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/init.d/openwrt/functions $(1)$(ZDIR)/init.d/openwrt/
	$(INSTALL_DATA) ./files/90-hold-offload $(1)$(ZDIR)/init.d/openwrt/custom.d/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/init.d/openwrt/zapret2 $(1)/etc/init.d/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/init.d/openwrt/90-zapret2 $(1)/etc/hotplug.d/iface/
endef

$(eval $(call BuildPackage,zapret2))
