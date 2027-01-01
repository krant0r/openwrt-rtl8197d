# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk

PKG_NAME:=tailsocks
PKG_VERSION:=1.9.1
PKG_RELEASE:=2

PKG_SOURCE:=$(PKG_NAME)-$(PKG_VERSION).tar.gz
PKG_SOURCE_URL:=https://codeload.github.com/ItalyPaleAle/tailsocks/tar.gz/refs/tags/v$(PKG_VERSION)?
PKG_HASH:=94a0473a8fdde48fb26ac54fc9b70d8979918f727a60ae6e42c652520f5e18f0

PKG_LICENSE:=MIT
PKG_LICENSE_FILES:=LICENSE.md

# go.mod requires go 1.27.5
PKG_BUILD_DEPENDS:=golang1.27/host
PKG_BUILD_PARALLEL:=1
PKG_BUILD_FLAGS:=no-mips16

GO_PKG:=github.com/italypaleale/tailsocks
GO_PKG_BUILD_PKG:=$(GO_PKG)
GO_PKG_LDFLAGS_X:=$(GO_PKG)/buildinfo.AppVersion=v$(PKG_VERSION) $(GO_PKG)/buildinfo.Production=1
# Without the functions of Tailscale that a proxy does not need, see the recipe of tailscale
# in feeds-overlay: --min --add=netstack,udptransport,nattraversal,portmapper,dns,useroutes,
# useexitnode,advertiseroutes,advertiseexitnode,unixsocketidentity,health,ipnbus,bakedroots,
# gro,oauthkey,serve,outboundproxy,logtail,c2n
GO_PKG_TAGS:=ts_omit_ace,ts_omit_acme,ts_omit_androidbin,ts_omit_androiddns,ts_omit_appconnectors,ts_omit_aws,ts_omit_bird,ts_omit_cachenetmap,ts_omit_captiveportal,ts_omit_capture,ts_omit_cliconndiag,ts_omit_clientmetrics,ts_omit_clientupdate,ts_omit_cloud,ts_omit_colorable,ts_omit_completion,ts_omit_completion_scripts,ts_omit_conn25,ts_omit_connreject,ts_omit_dbus,ts_omit_debug,ts_omit_debugeventbus,ts_omit_debugportmapper,ts_omit_desktop_sessions,ts_omit_dnsresolvecache,ts_omit_doctor,ts_omit_drive,ts_omit_exitnodehealth,ts_omit_favorites,ts_omit_flashappliance,ts_omit_hujsonconf,ts_omit_identityfederation,ts_omit_iptables,ts_omit_kube,ts_omit_linkspeed,ts_omit_linuxdnsfight,ts_omit_listenrawdisco,ts_omit_netlog,ts_omit_networkmanager,ts_omit_osrouter,ts_omit_portlist,ts_omit_posture,ts_omit_qrcodes,ts_omit_relayserver,ts_omit_remoteconfig,ts_omit_resolved,ts_omit_routecheck,ts_omit_runtimemetrics,ts_omit_sdnotify,ts_omit_serviceclientprefs,ts_omit_ssh,ts_omit_synology,ts_omit_syslog,ts_omit_syspolicy,ts_omit_systray,ts_omit_taildrop,ts_omit_tailnetlock,ts_omit_tap,ts_omit_tpm,ts_omit_tundevstats,ts_omit_useproxy,ts_omit_usermetrics,ts_omit_wakeonlan,ts_omit_webbrowser,ts_omit_webclient

include $(INCLUDE_DIR)/package.mk
include $(TOPDIR)/feeds/packages/lang/golang/golang-package.mk

define Package/tailsocks
  SECTION:=net
  CATEGORY:=Network
  SUBMENU:=VPN
  TITLE:=SOCKS5 and HTTP proxy into a Tailscale network
  URL:=https://github.com/ItalyPaleAle/tailsocks
  DEPENDS:=$(GO_ARCH_DEPENDS) +ca-bundle +kmod-loop
endef

define Package/tailsocks/description
  A SOCKS5 and an HTTP proxy that send their traffic through a Tailscale
  exit node. Runs entirely in userspace: no TUN device and no interface.
endef

define Package/tailsocks/conffiles
/etc/config/tailsocks
/etc/tailsocks/
endef

# The flash file system packs the program to 8.3 MB, squashfs to 6.2 MB. The init script mounts it.
# With blocks of 128k the router unpacks 128 KB for every page it reads back when memory is short,
# and the program does not get to its start in two minutes.
define Package/tailsocks/install
	$(INSTALL_DIR) $(1)/usr/bin $(1)/etc/init.d $(1)/etc/config
	$(INSTALL_DIR) $(1)/usr/lib/tailsocks/bin $(PKG_BUILD_DIR)/image
	$(INSTALL_BIN) $(GO_PKG_BUILD_BIN_DIR)/tailsocks $(PKG_BUILD_DIR)/image/
	$(RSTRIP) $(PKG_BUILD_DIR)/image
	$(STAGING_DIR_HOST)/bin/mksquashfs4 $(PKG_BUILD_DIR)/image $(1)/usr/lib/tailsocks/tailsocks.squashfs \
		-noappend -comp xz -b 32k -root-owned -no-progress
	$(LN) ../lib/tailsocks/bin/tailsocks $(1)/usr/bin/tailsocks
	$(INSTALL_BIN) ./files/tailsocks.init $(1)/etc/init.d/tailsocks
	$(INSTALL_CONF) ./files/tailsocks.config $(1)/etc/config/tailsocks
endef

define Package/tailsocks/prerm
#!/bin/sh
[ -z "$${IPKG_INSTROOT}" ] || exit 0
/etc/init.d/tailsocks stop
grep -q ' /usr/lib/tailsocks/bin ' /proc/mounts || exit 0
# The program needs some seconds to end. A mounted image would keep its place in the flash
for i in 1 2 3 4 5 6 7 8; do
	umount /usr/lib/tailsocks/bin 2>/dev/null && exit 0
	sleep 1
done
umount -l /usr/lib/tailsocks/bin 2>/dev/null
exit 0
endef

$(eval $(call BuildPackage,tailsocks))
