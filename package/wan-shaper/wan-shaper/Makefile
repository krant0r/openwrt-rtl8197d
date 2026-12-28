# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk

PKG_NAME:=wan-shaper
PKG_VERSION:=1.0
PKG_RELEASE:=1

PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define Package/wan-shaper
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Upload limit in the Ethernet switch
  DEPENDS:=+kmod-sched-core +tc-tiny
  PKGARCH:=all
endef

define Package/wan-shaper/description
  Limits what a port of the switch sends, so that uploads do not raise the ping.
  The switch does it itself, together with hardware NAT.
endef

define Package/wan-shaper/conffiles
/etc/config/wan-shaper
endef

define Build/Compile
endef

define Package/wan-shaper/install
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d $(1)/etc/hotplug.d/net
	$(INSTALL_CONF) ./files/wan-shaper.config $(1)/etc/config/wan-shaper
	$(INSTALL_BIN) ./files/wan-shaper.init $(1)/etc/init.d/wan-shaper
	$(INSTALL_DATA) ./files/wan-shaper.hotplug $(1)/etc/hotplug.d/net/30-wan-shaper
endef

$(eval $(call BuildPackage,wan-shaper))
