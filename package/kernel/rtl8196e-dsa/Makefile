# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=rtl8196e-dsa
PKG_RELEASE:=1

include $(INCLUDE_DIR)/package.mk

define KernelPackage/rtl8196e-dsa
  SUBMENU:=Network Devices
  TITLE:=Realtek RTL8197D/RTL8196E built-in 5-port switch DSA driver
  DEPENDS:=@TARGET_rtl8197d +kmod-dsa +kmod-phylink
  FILES:= \
	$(PKG_BUILD_DIR)/tag_rtl8196e.ko \
	$(PKG_BUILD_DIR)/rtl8196e_dsa.ko
  AUTOLOAD:=$(call AutoLoad,35,tag_rtl8196e rtl8196e_dsa,1)
endef

define KernelPackage/rtl8196e-dsa/description
  Linux DSA switch driver and zero-copy tagger for the built-in 5-port
  L2/L3/L4 switch ASIC on Realtek RTL8197D/RTL8196E SoCs.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" \
		EXTRA_CFLAGS="-I$(LINUX_DIR)/drivers/net/ethernet/rtl8196e-eth" \
		modules
endef

$(eval $(call KernelPackage,rtl8196e-dsa))
