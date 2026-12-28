# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk

PKG_NAME:=wired-8021x
PKG_VERSION:=1.0
PKG_RELEASE:=1

PKG_LICENSE:=GPL-2.0-only
PKG_BUILD_FLAGS:=nonshared

include $(INCLUDE_DIR)/package.mk

define Package/wired-8021x
  SECTION:=net
  CATEGORY:=Network
  SUBMENU:=WirelessAPD
  TITLE:=802.1X for Ethernet ports, client and authenticator
  # The programs come from the image. The hostapd and wpa_supplicant of a full or mesh variant of
  # wpad have the "wired" driver and RADIUS, so this is not a dependency on one of them.
  DEPENDS:=+ucode +ucode-mod-fs +ucode-mod-log +ucode-mod-socket +ucode-mod-ubus +ucode-mod-uci +ucode-mod-uloop
  PKGARCH:=all
endef

define Package/wired-8021x/description
  Two roles from one config file: log in with 802.1X on an upstream port, and let a device into
  the bridge of the LAN only after a RADIUS server has accepted it.
endef

define Package/wired-8021x/conffiles
/etc/config/wired8021x
endef

define Build/Compile
endef

define Package/wired-8021x/install
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d $(1)/usr/libexec/wired-8021x
	$(INSTALL_CONF) ./files/wired8021x.config $(1)/etc/config/wired8021x
	$(INSTALL_BIN) ./files/wired-8021x.init $(1)/etc/init.d/wired-8021x
	$(INSTALL_BIN) ./files/run.sh $(1)/usr/libexec/wired-8021x/run.sh
	$(INSTALL_DATA) ./files/prepare.uc $(1)/usr/libexec/wired-8021x/prepare.uc
	$(INSTALL_DATA) ./files/watch.uc $(1)/usr/libexec/wired-8021x/watch.uc
endef

# Without this a protected port would stay closed for ever, with nothing left to open it.
define Package/wired-8021x/prerm
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || /etc/init.d/wired-8021x release
exit 0
endef

$(eval $(call BuildPackage,wired-8021x))
