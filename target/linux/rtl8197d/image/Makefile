# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/image.mk

define Build/zboot-bin
	$(TARGET_CROSS)objcopy -O binary -R .reginfo -R .note -R .comment -R .mdebug -S $(KDIR)/vmlinuz $@
endef

define Build/zboot-initramfs-bin
	$(TARGET_CROSS)objcopy -O binary -R .reginfo -R .note -R .comment -R .mdebug -S $(subst vmlinux,vmlinuz,$<) $@
endef

define Build/rtk-cs6c
	python3 $(CURDIR)/mkcs6c.py $(IMAGE_KERNEL) \
		$$($(TARGET_CROSS)readelf -h $(KDIR)/vmlinuz | awk '/Entry point/{print $$NF}') \
		$(IMAGE_ROOTFS) $@
endef

define Build/sercomm-mtd4
	python3 $(CURDIR)/mksercomm.py $(IMAGE_KERNEL) \
		$$($(TARGET_CROSS)readelf -h $(KDIR)/vmlinuz | awk '/Entry point/{print $$NF}') \
		$(IMAGE_ROOTFS) $@
endef

define Build/beeline-factory
	python3 $(CURDIR)/mksercomm.py $(IMAGE_KERNEL) \
		$$($(TARGET_CROSS)readelf -h $(KDIR)/vmlinuz | awk '/Entry point/{print $$NF}') \
		$(IMAGE_ROOTFS) $@.mtd4
	python3 $(CURDIR)/mkbeeline.py $@.mtd4 $@
	rm -f $@.mtd4
endef

define Build/dir815ac-factory
	$(call Image/BuildDTB,$(DEVICE_DTS_DIR)/rtl8197d-beeline-smartbox-one-dir815ac.dts,$@.dtb)
	$(TARGET_CROSS)objcopy -O binary -R .reginfo -R .note -R .comment -R .mdebug -S $(KDIR)/vmlinuz $@.vmlinuz
	cat $@.vmlinuz $@.dtb > $@.kernel
	python3 $(CURDIR)/mkdir815ac.py $@.kernel \
		$$($(TARGET_CROSS)readelf -h $(KDIR)/vmlinuz | awk '/Entry point/{print $$NF}') \
		$(IMAGE_ROOTFS) $@
	rm -f $@.dtb $@.vmlinuz $@.kernel
endef

# <sys|mbp> <v4|v5>: the image for sysupgrade or with the MBP1 header, version of MouseBOOT
define Build/mouseboot
	$(call Image/BuildDTB,$(DEVICE_DTS_DIR)/rtl8197d-beeline-smartbox-one-mouseboot$(if $(filter v5,$(word 2,$(1))),-v5).dts,$@.dtb)
	$(TARGET_CROSS)objcopy -O binary -R .reginfo -R .note -R .comment -R .mdebug -S $(KDIR)/vmlinuz $@.vmlinuz
	cat $@.vmlinuz $@.dtb > $@.kernel
	$(TARGET_CROSS)gcc -mno-abicalls -fno-pic -nostdlib -Wl,-Ttext=0x80600000 -Wl,--build-id=none \
		-o $@.elf $(CURDIR)/mouseboot-stub.S
	$(TARGET_CROSS)objcopy -O binary -j .text $@.elf $@.stub
	python3 $(CURDIR)/mkmouseboot.py $@.kernel \
		$$($(TARGET_CROSS)readelf -h $(KDIR)/vmlinuz | awk '/Entry point/{print $$NF}') \
		$@.stub $(IMAGE_ROOTFS) $@.sys $@.mbp $(word 2,$(1))
	mv $@.$(word 1,$(1)) $@
	rm -f $@.dtb $@.vmlinuz $@.kernel $@.elf $@.stub $@.sys $@.mbp
endef

define Device/Default
  PROFILES := Default
  KERNEL_NAME := vmlinux
  KERNEL := zboot-bin | append-dtb
  KERNEL_INITRAMFS := zboot-initramfs-bin | append-dtb
  IMAGES := factory-cs6c.bin sysupgrade.bin
  IMAGE/factory-cs6c.bin := rtk-cs6c
  IMAGE/sysupgrade.bin := rtk-cs6c
endef

define Device/beeline_smartbox-n300
  DEVICE_VENDOR := Beeline
  DEVICE_MODEL := Smart Box (N300)
  DEVICE_DTS := rtl8197d-beeline-smartbox-n300
  DEVICE_DTS_DIR := ../files-6.18/arch/mips/boot/dts/realtek
  DEVICE_PACKAGES := kmod-rtl8192ce wpad-mesh-mbedtls
endef
TARGET_DEVICES += beeline_smartbox-n300

define Device/beeline_smartbox-one
  DEVICE_VENDOR := Beeline
  DEVICE_MODEL := Smart Box One
  DEVICE_DTS := rtl8197d-beeline-smartbox-one
  DEVICE_DTS_DIR := ../files-6.18/arch/mips/boot/dts/realtek
  DEVICE_PACKAGES := kmod-gpio-button-hotplug kmod-rtl8192ee kmod-rtl8821ae kmod-usb-storage kmod-fs-vfat kmod-nls-cp437 kmod-nls-iso8859-1 kmod-nls-utf8 block-mount usbutils wpad-mesh-mbedtls
  IMAGES := factory-beeline.img factory-dir815ac.bin factory-mouseboot.mbp sysupgrade.bin sysupgrade-mouseboot.bin sysupgrade-mouseboot-v5.bin
  IMAGE/factory-beeline.img := beeline-factory
  IMAGE/factory-dir815ac.bin := dir815ac-factory
  IMAGE/factory-mouseboot.mbp := mouseboot mbp v4
  IMAGE/sysupgrade.bin := sercomm-mtd4
  IMAGE/sysupgrade-mouseboot.bin := mouseboot sys v4
  IMAGE/sysupgrade-mouseboot-v5.bin := mouseboot sys v5
endef
TARGET_DEVICES += beeline_smartbox-one

$(eval $(call BuildImage))
