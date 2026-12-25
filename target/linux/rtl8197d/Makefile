# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

ARCH:=mips
BOARD:=rtl8197d
BOARDNAME:=Realtek RTL8197D/DL (Lexra RLX5281)
CPU_TYPE:=lx5280
FEATURES:=squashfs usb pci
SUBTARGETS:=generic
KERNEL_PATCHVER:=6.18
KERNELNAME:=vmlinux vmlinuz
IMAGES_DIR:=../../..

define Target/Description
	Realtek RTL8197D / RTL8197DL (Lexra RLX5281) routers such as Beeline Smart Box N300 and Smart Box One.
endef

include $(INCLUDE_DIR)/target.mk

DEFAULT_PACKAGES += kmod-rtl8196e-dsa kmod-usb-core kmod-usb-ehci kmod-usb-ohci kmod-usb2 kmod-usb-storage kmod-fs-ext4 block-mount

$(eval $(call BuildTarget))
