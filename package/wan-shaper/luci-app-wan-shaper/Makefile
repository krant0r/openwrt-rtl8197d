# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-wan-shaper
PKG_VERSION:=1.0
PKG_RELEASE:=1

LUCI_TITLE:=LuCI page for the upload limit in the switch
LUCI_DEPENDS:=+luci-base +wan-shaper
LUCI_PKGARCH:=all

PKG_LICENSE:=GPL-2.0-only

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
