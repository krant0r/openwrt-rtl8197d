# Инженерный план реализации Linux DSA для Realtek RTL8197D / RTL8196E (Beeline Smart Box One & N300) с сохранением HW NAT и план стенда с управляемым свитчом

**Дата:** 2026-12-25  
**Базовая кодовая база:** `openwrt-rtl8197d/target/linux/rtl8197d/files-6.18/drivers/net/ethernet/rtl8196e-eth/`  
**Целевое ядро:** Linux 6.18.68 (`mips_lx5280_musl`, big-endian Lexra RLX5280 / RLX4181)  
**Платформы:** Beeline Smart Box One (в т.ч. ревизия с загрузчиком DIR-815/AC), Beeline Smart Box N300  

---

## 1. Резюме архитектуры и подтверждённые аппаратные факты

Встроенный Ethernet-контроллер SoC RTL8197D / RTL8196E — это **5-портовый управляемый L2/L3/L4 коммутатор (ASIC семейства RTL865xC)** с внутренним CPU-портом, подключённым через DMA-кольца дескрипторов `rtl_pktHdr` / `rtl_mBuf`.

Все аппаратные параметры ниже подтверждены непосредственно по исходникам драйвера (`rtl8196e_regs.h`, `rtl8196e_desc.h`, `rtl8196e_hw.c`, `rtl8196e_ring.c`, `rtl8196e_hwnat.c`):

| Компонент ASIC | Размер / Параметры | Источник в коде |
|---|---|---|
| Встроенные PHY-порты | **5 портов (0..4)**, 10/100 Мбит/с Full/Half, MDIO-окно `MDCIOCR`/`MDCIOSR`, статус `PSRP0 + (port << 2)`, управление `PCRP0 + (port << 2)` | `rtl8196e_regs.h:256`, `rtl8196e_hw.c:648-722` |
| CPU-порт | В таблицах VLAN/L2: бит 5 (`RTL8196E_CPU_PORT_MASK = 0x20`). В регистрах MAC/буферов/диагностики: порт 6 (`PCRP6`, `PBFCR6`, `P6_DCR0`) | `rtl8196e_regs.h:89,129,255`, `rtl8196e_hw.c:822` |
| Таблица VLAN (`RTL8196E_TBL_VLAN = 6`) | **16 записей** (`RTL8196E_VLAN_TABLE_SIZE = 16`), `vid` 12 бит (1..4095), `fid` 2 бита (**4 FID: 0..3**), `member_ports` 9 бит, `untag_ports` 9 бит | `rtl8196e_regs.h:254`, `rtl8196e_hw.c:234,569-576` |
| Портовый PVID (`PVCR0`) | 12-битный PVID на каждый порт (порты 0..8), по два порта в 32-битном регистре | `rtl8196e_hw.c:515-532` |
| VLAN Ingress Filter (`VCR0`) | Побитовая маска `EN_ALL_PORT_VLAN_INGRESS_FILTER` (`0x1ff << 0`), 1 бит на порт | `rtl8196e_regs.h:99-103`, `rtl8196e_hw.c:758-760` |
| Таблица NETIF (`RTL8196E_TBL_NETIF = 4`) | **8 записей** (`RTL8196E_NETIF_TABLE_SIZE = 8`): MAC (48 бит), VID (12 бит), MTU, бит `NETIF_EN_HW_ROUTE` (word1 bit 29). Привязка порт → NETIF в `PLITIMR` (3 бита/порт) | `rtl8196e_regs.h:239,253`, `rtl8196e_hw.c:535-550,593-645` |
| Таблица L2 FDB (`RTL8196E_TBL_L2 = 0`) | **1024 записи** (256 строк × 4 way). Хэш: `XOR(mac[0..5], fid_hash[fid])`, где `fid_hash = {0x00, 0x0f, 0xf0, 0xff}`. Поля: `auth`, `fid[1:0]`, `nhFlag`, `srcBlock`, `agingTime[1:0]`, `isStatic`, `toCPU`, `portmask[8:0]` | `rtl8196e_hw.c:260-272,886-916,1095-1173` |
| STP-состояние порта | `PCRP0 + (port << 2)`, поле `STP_PortST_MASK` (`3 << 4`): Disabled(0), Blocking(1), Learning(2), Forwarding(3) | `rtl8196e_regs.h:155-156`, `rtl8196e_hw.c:809-820` |
| HW NAT (ASIC L3/L4 NAPT) | `EXT_IP` (16), `NEXT_HOP` (32), `L3_ROUTE` (8), `ARP` (512), `L4_NAPT` (1024, 4-way Enhanced Hash1) | `rtl8196e_hwnat.c:36-40` |
| RX-дескриптор (`rtl_pktHdr`) | `ph_portlist & 0x7` = **source physical port (0..4)**; `ph_vlanId` (12 бит), `ph_vlanTagged` (1 бит), `ph_reason` (16 бит), `ph_flags` (`CSUM_IP_OK`, `CSUM_TCPUDP_OK`, `PKT_BCAST`, `PKT_MCAST`) | `rtl8196e_desc.h:47-105`, `rtl8196e_ring.c:711-712,754-758` |
| TX-дескриптор (`rtl_pktHdr`) | `ph_portlist & 0x3f` = **прямая битовая маска портов назначения** (при сброшенном `PKTHDR_HWLOOKUP`); `ph_vlanId` (12 бит); `_flags2._tx._txCVlanTagAutoAdd` (6 бит) | `rtl8196e_desc.h:89-103`, `rtl8196e_ring.c:496-501` |

---

## 2. Механизм передачи per-port метаданных (DSA Tagger vs Out-of-Band Metadata)

### 2.1. Что реально умеет железо
В отличие от внешних свитчей на MDIO (MT7530, RTL8365MB), здесь CPU-интерфейс и свитч находятся в одном SoC-драйвере и обмениваются метаданными **вне Ethernet-кадра — прямо в полях DMA-дескриптора `rtl_pktHdr`**:
- **RX:** ASIC сам заполняет `ph->ph_portlist & 0x7` (порт-источник 0..4), `ph->ph_vlanId` и `ph->ph_vlanTagged`. Никакой 4-байтный CPU-тег в payload кадра на RX-кольце не вставляется и не требуется.
- **TX:** При `ph->ph_flags = PKTHDR_USED | PKT_OUTGOING` (без `PKTHDR_HWLOOKUP`) ASIC выполняет **direct TX** строго на порты из битовой маски `ph->ph_portlist & 0x3f` (для порта `p`: `BIT(p)`) с VLAN ID `ph->ph_vlanId`.

### 2.2. Сравнение вариантов реализации DSA tagger в Linux 6.18.68

| Вариант | RX | TX | Копирование / `memmove` | Расход записей VLAN ASIC | 802.1Q transparency | Совместимость с Linux 6.18 DSA |
|---|---|---|---|---|---|---|
| **A. `DSA_TAG_PROTO_8021Q` (`tag_8021q.c`)** | По служебному VID в 802.1Q | Вставка служебного VID | Да (push/pull VLAN) | **−5..−10 из 16 записей** (критично!) | Ограничена (конфликты VID, double-tag) | Штатная, но не подходит для таблицы на 16 VLAN |
| **B. In-band 4B заголовок после MAC (`tag_rtl4_a` / свой)** | `memmove` 12 B MAC на каждый RX-пакет | `memmove` 12 B MAC на каждый TX-пакет | **Да (2× `memmove` на пакет)** | 0 | Полная | Штатная, но лишняя нагрузка на Lexra 400–620 МГц |
| **C. `skb->cb` между `tag_xmit` и `ndo_start_xmit`** | — | **СЛОМАНО**: `dsa_enqueue_skb()` → `dev_queue_xmit()` → qdisc **перезаписывает `skb->cb`** (`qdisc_skb_cb`) | Нет | 0 | Полная | **Несовместимо** с qdisc / `dev_queue_xmit` |
| **D. Гибрид (РЕКОМЕНДУЕМЫЙ): `METADATA_HW_PORT_MUX` на RX + 4B программный trailer на TX (`tag_rtl8196e`)** | **Zero-copy** через встроенный в `net/dsa/tag.c:71` `METADATA_HW_PORT_MUX` | **Zero-copy** 4B trailer (`needed_tailroom = 4`), снимается в `rtl8196e_start_xmit()` до DMA | **Ноль `memmove`!** Только pointer/len | **0 записей** | **100% прозрачность** (любые 802.1Q / QinQ кадры) | **Полностью нативно для Linux 6.18** |

### 2.3. Детали выбранного варианта D (`METADATA_HW_PORT_MUX` + 4B TX trailer)

1. **RX-путь (zero-copy, уже поддерживается в `net/dsa/tag.c:71-84`):**
   - При инициализации conduit-интерфейса (`eth0`) драйвер один раз выделяет массив из 5 статических объектов `struct metadata_dst *dsa_meta[RTL8196E_NUM_PHY_PORTS]` через `metadata_dst_alloc(0, METADATA_HW_PORT_MUX, GFP_KERNEL)` с `md_dst->u.port_info.port_id = port` (точно так же делают upstream-драйверы `mtk_eth_soc.c:3965` и `airoha_eth.c:2920` в этом же ядре 6.18.68).
   - В `rtl8196e_ring_rx_poll()` на каждый принятый кадр с `src_port = ph->ph_portlist & 0x7`:
     ```c
     if (likely(src_port < RTL8196E_NUM_PHY_PORTS && priv->dsa_meta[src_port]))
         skb_dst_set_noref(skb, &priv->dsa_meta[src_port]->dst);
     ```
   - Кадр отдаётся через `napi_gro_receive(napi, skb)` на conduit `eth0`. Ядро видит `netdev_uses_dsa(eth0)`, передаёт `skb` в `dsa_switch_rcv()`, который проверяет `md_dst->type == METADATA_HW_PORT_MUX`, снимает `metadata_dst`, подставляет `skb->dev = dsa_conduit_find_user(dev, 0, port)`, выставляет `dsa_default_offload_fwd_mark(skb)` (если порт в offloaded bridge) и доставляет кадр на `wan` / `lan1`..`lan4`.
   - **Цена на CPU:** 1 запись указателя в `skb->_skb_refdst`, ноль аллокаций, ноль `memmove`.

2. **TX-путь (zero-copy 4-байтный программный trailer):**
   - Регистрируется лёгкий DSA tagger `tag_rtl8196e` (`DSA_TAG_PROTO_RTL8196E`) с `needed_tailroom = 4`, `needed_headroom = 0`.
   - `dsa_user_xmit()` (`net/dsa/user.c:942-950`) сам гарантирует `skb_ensure_writable_head_tail(skb, dev)` и `eth_skb_pad(skb)` до 60 байт.
   - В `rtl8196e_tag_xmit(skb, dev)`:
     - Читается `port = dsa_user_to_port(dev)->index`.
     - Определяется `vid`: если кадр уже содержит 802.1Q тег (`eth_type_vlan(skb->protocol)`), извлекается VID из заголовка; иначе берётся PVID порта (или 0 для untagged direct TX, если egress untag не требует VID).
     - В хвост `skb` дописывается 4-байтный мета-трейлер `__be32` (magic 8 бит `0x96` + flags 4 бита + port 4 бита + vid 12 бит + reserved 4 бита) через `skb_put(skb, 4)` — **без `memmove`** и без сдвига `ethhdr` (поэтому qdisc, BPF и `tcpdump -i eth0` видят валидный Ethernet-заголовок).
   - В `rtl8196e_start_xmit(skb, conduit)`:
     - Если conduit работает в DSA-режиме, читаются последние 4 байта, проверяется magic `0x96`, извлекаются `port` и `vid`, и выполняется `skb->len -= 4` (или `__skb_trim(skb, skb->len - 4)`) **до** `dma_cache_wback_inv()` и `rtl8196e_ring_tx_submit()`.
     - В `rtl8196e_ring_tx_submit()` передаётся `portlist = BIT(port)`, `vid = vid`.
   - **Важное замечание по MTU в `rtl8196e_ring.c:458`:** сейчас в `rtl8196e_ring_tx_submit()` стоит жёсткая проверка `if (unlikely(len > 1518)) return -EINVAL;`. При MTU=1500 + 802.1Q (4B) = 1518 B она проходит впритык, но при PPPoE+VLAN (1508+18=1526 B) или QinQ (1522 B) пакет будет отброшен! Нужно поднять лимит до `RTL8196E_CLUSTER_SIZE - ETH_FCS_LEN` (например, `1536` или `1600` байт, так как `PCRP0..4` и `PCRP6` на RTL8197D уже настроены на `AcptMaxLen_16K`, а буфер `RTL8196E_CLUSTER_SIZE = 1700`).

---

## 3. Физический маппинг портов, PHY, LED и MIB-счётчики

### 3.1. Маппинг портов по DTS и коду драйвера
По `dts/rtl8197d-beeline-smartbox-one.dts` и `dts/rtl8197d-beeline-smartbox-one-dir815ac.dts`:
- **Port 0** (`member-ports = 0x01`) → **`wan`** (PHY ID 0)
- **Port 1** (`0x02`) → **`lan1`** (PHY ID 1)
- **Port 2** (`0x04`) → **`lan2`** (PHY ID 2)
- **Port 3** (`0x08`) → **`lan3`** (PHY ID 3)
- **Port 4** (`0x10`) → **`lan4`** (PHY ID 4)
- **Port 5** (`0x20` в маске таблиц VLAN/L2) → **CPU-порт** (`ethernet = <&ethernet>`).

Для **Beeline Smart Box N300** (`dts/rtl8197d-beeline-smartbox-n300.dts`):
- Сейчас узел `&ethernet` пустой (без `interface@0`/`interface@1`), поэтому драйвер падает в дефолт из `rtl8196e_dt.c:30` (только порт 4). При переходе на DSA в `smartbox-n300.dts` нужно явно описать все 5 физических портов (проверив на живой плате N300 соответствие port 0 = WAN, ports 1..4 = LAN1..LAN4, и маркировку на корпусе).
- **Важно проверить физический порядок разъёмов LAN1..LAN4 на корпусе Smart Box One** на этапе 1 (тест T1.1): порт 1..4 может идти слева направо или справа налево относительно надписей на корпусе — в DTS это легко правится полем `label = "lan1"`..`"lan4"` без изменения драйвера.

### 3.2. PHY / MDIO / Phylink / Link status
- Все 5 PHY встроенные, MDIO-адреса 0..4, доступ через `rtl8196e_mdio_read()`/`rtl8196e_mdio_write()` (`MDCIOCR`/`MDCIOSR`).
- Рекомендуется зарегистрировать в драйвере стандартный `struct mii_bus` (`ds->user_mii_bus` или внутренний `mdio` узел в DTS) поверх `MDCIOCR`/`MDCIOSR`. Тогда **phylink** в Linux 6.18 DSA автоматически обеспечит:
  - `ethtool lan1` / `wan` (поддерживаемые и анонсируемые режимы 10/100 Half/Full, auto-negotiation, pause, переключение скорости/дуплекса `ethtool -s lan1 speed 100 duplex full autoneg off`);
  - корректный `carrier` (Link UP/DOWN) на каждом порту и в LuCI **Status → Overview → Port status**;
  - синхронизацию состояния порта через `phylink_mac_link_up`/`down` (управление `EnablePHYIf` / STP / MAC state в `PCRP0 + (port << 2)`).
- При этом прерывание `LINK_CHANGE_IE` / чтение `PSRP0 + (port << 2)` можно использовать как быстрый триггер для `phylink_mac_change()`.

### 3.3. Аппаратные LED
- В `rtl8196e_hw.c:441-494` пинмукс LED-выводов (GPIO 10..14 → `LED_PORT0..4` в `PIN_MUX_SEL_2`, смещение `0x44` syscon) управляется один раз при `probe()` на основе `gpio-line-names` и `realtek,led-pads`, а яркость — через `LEDCREG`/`DIRECTLCR`.
- Эта логика полностью сохраняется в conduit/switch-драйвере и не конфликтует с DSA.

### 3.4. Per-port MIB-счётчики (аппаратные vs программные)
- **Факт из кода:** в текущем драйвере `rtl8196e-eth` аппаратные MIB-счётчики портов свитча (блок `SWCORECNR = SWCORE_BASE + 0x6000`, см. `rtl8196e_regs.h:87`) **не реализованы** — там объявлен только диагностический `P6_DCR0` (`DESCDIAG_BASE + 0x070`).
- В DSA программные счётчики (`dev_sw_netstats_rx_add` / `dev_sw_netstats_tx_add`) считают только трафик, **прошедший через CPU**. Трафик, скоммутированный аппаратно `lan1 ↔ lan2` или прошедший через HW NAT `lan1 ↔ wan`, в программные счётчики netdev не попадает.
- **План для DSA:** реализовать `ds->ops->get_strings`, `get_sset_count`, `get_ethtool_stats` (и `get_stats64` опционально) с чтением аппаратных 32-битных MIB-счётчиков ASIC (окно `MIB_COUNTER_BASE = SWCORE_BASE + 0x1000` по карте RTL865xC SDK — **обязательно верифицировать смещения на живом RTL8197D** в рамках Milestone 1 перед включением в `ethtool -S`, чтобы не полагаться на недокументированные адреса!). До верификации MIB-регистров `ethtool -S` отдаёт SW-счётчики DSA + диагностику ring/hwnat.

---

## 4. Bridge, VLAN Filtering, PVID, FDB и аппаратные лимиты ASIC

### 4.1. Критические аппаратные лимиты ASIC RTL8197D / RTL8196E
Эти ограничения напрямую диктуют архитектуру DSA-драйвера:

1. **Максимум 16 записей в аппаратной таблице VLAN (`RTL8196E_VLAN_TABLE_SIZE = 16`):**
   - Таблица VLAN адресуется по индексу `0..15`, а внутри каждой записи хранится 12-битный `vid` (1..4095).
   - **Последствие:** одновременно в аппаратном свитче может существовать **не более 16 различных VLAN ID** (включая служебные VLAN для standalone-портов!).
   - **Если на trunk-порту или bridge попытаться добавить 17-й VLAN:** `port_vlan_add()` обязан вернуть `-ENOSPC` (с понятным `NL_SET_ERR_MSG_MOD(extack, "RTL8197D ASIC supports max 16 active VLANs")`), а не молча перезаписать чужую запись!
   - **Оптимизация расхода слотов для standalone-портов:**
     - Если каждый из 5 standalone-портов получит свой отдельный VLAN, это съест 5 из 16 слотов (останется 11).
     - **Но лучше:** когда порт переходит в bridge (например, `lan1..lan4` в `br-lan`), его standalone-VLAN **освобождается**! В типовой конфигурации OpenWrt (`wan` standalone + `br-lan` из `lan1..lan4` с `vlan_filtering=1`) standalone-порт `wan` занимает всего **1 слот** (резервный VID, например 4094), оставляя **15 свободных аппаратных VLAN** для bridge/trunk/WAN VLAN!
     - Если все 5 портов в одном bridge — свободны все **16 VLAN**.

2. **Максимум 4 базы фильтрации FDB (`fid = 0..3`, 2 бита в VLAN word0):**
   - В L2-таблице (1024 записи) ключ поиска — `(MAC, FID)`, а не `(MAC, VID)`.
   - При наличии ≤ 4 VLAN можно выделить каждому VLAN свой уникальный FID (IVL — Independent VLAN Learning).
   - При наличии **5..16 VLAN** несколько VLAN будут разделять один FID (SVL — Shared VLAN Learning, например `fid = bridge_id & 3` или `vid % 4`, при этом WAN и LAN лучше разносить по разным FID). Это важно учитывать в тесте FDB: один и тот же MAC в двух разных VLAN с одинаковым FID может конфликтовать — в драйвере следует документировать политику выделения FID:
     - `FID 0` — standalone-порты (в т.ч. `wan`, где L2-обучение выключено или изолировано по VLAN);
     - `FID 1..3` — динамически распределяются по VLAN в bridge (первые 3 VLAN получают индивидуальные FID 1, 2, 3 — полноценный IVL; начиная с 4-го VLAN используется SVL по кругу `1 + (slot % 3)`, чтобы не пересекаться с `FID 0` WAN).

3. **Максимум 8 записей в таблице NETIF (`RTL8196E_NETIF_TABLE_SIZE = 8`):**
   - В `PLITIMR` к каждому физическому порту привязана **одна** запись NETIF по умолчанию, но на уровне L3/HW NAT выбор входящего/исходящего NETIF в RTL865xC осуществляется **по VID** (каждая запись NETIF содержит поле `vid[11:0]` в `word0[12:1]`!).
   - Значит, аппаратная L3-маршрутизация / HW NAT может одновременно обслуживать **до 8 различных L3-интерфейсов (VLAN)** — например: `br-lan` (VLAN 1), `wan` (VLAN 2), `br-lan.10`, `br-lan.20`, `wan.30` и т.д. (с учётом лимита 8 записей в `L3_ROUTE`).

### 4.2. Реализация режимов работы портов в `dsa_switch_ops`

1. **Standalone-порты (изоляция по умолчанию до добавления в bridge):**
   - Каждый standalone-порт `p` получает уникальный внутренний VID (выделяется из пула `4090..4094`, или динамически свободный неиспользуемый VID), где `member_ports = BIT(p) | BIT(5)` (только сам порт + CPU), `untag_ports = BIT(p)` (CPU получает кадры как есть, или с тегом/без — см. ниже), `PVID(p) = standalone_vid`.
   - Включается `VCR0` (VLAN Ingress Filter) на порту `p`? **Внимание:** если на standalone-порту `wan` пользователь создаст VLAN-субинтерфейс `wan.20` (802.1Q поверх standalone-порта без bridge), то с включённым `VCR0` и отсутствием VID 20 в таблице VLAN ASIC отбросит входящий тегированный кадр VID 20!
   - **Решение:**
     - В Linux 6.18 DSA для 802.1Q субинтерфейсов поверх standalone-порта ядро вызывает `port_vlan_add()` **если** `ds->vlan_filtering_is_global = false` и драйвер обрабатывает `NETDEV_CHANGEUPPER` / `rx_filtering` (либо `dsa_port_vlan_rx_add_vid`, в 6.18 это `port_vlan_add` при `BRIDGE_VLAN_INFO` или `ndo_vlan_rx_add_vid` — в DSA `dsa_user_vlan_rx_add_vid` вызывает `port_vlan_add` автоматически!).
     - Поэтому на standalone-порту **включаем `VCR0` (ingress filter)** + регистрируем standalone PVID (только `BIT(p) | BIT(5)`), а при создании `wan.20` ядро само вызовет `port_vlan_add(wan, vid=20)`, добавив запись VLAN 20 с `member_ports = BIT(0) | BIT(5)`, `untag_ports = 0`!
     - Результат: **100% аппаратная изоляция standalone-портов** (L2-трафик между `lan1` и `lan2` физически не может пройти в ASIC, т.к. у них разные VLAN, в каждом только сам порт и CPU), и при этом `wan.20` работает аппаратно!
   - Также на standalone-портах отключается hardware L2 forwarding к другим портам (членство в VLAN только `{p, CPU}`), а в `FFCR` включён `EN_UNUNICAST_TOCPU | EN_UNMCAST_TOCPU`.

2. **Bridge offload (`vlan_filtering = 0` и `vlan_filtering = 1`):**
   - **`port_bridge_join(ds, port, bridge, ...)` / `port_bridge_leave()`:**
     - При `vlan_filtering = 0`: все порты одного bridge объединяются в **один общий bridge-VLAN** (резервный VID, например `4089 - bridge.num`), `member_ports = bridge_portmask | BIT(5)`, `untag_ports = bridge_portmask`, `PVID(p) = bridge_vid`, `VCR0[p] = 0` (чтобы любые 802.1Q кадры прозрачно проходили сквозь VLAN-unaware bridge без фильтрации).
     - Аппаратный L2 forwarding между портами одного bridge работает на полной wire-speed (~94 Мбит/с) при ~0% CPU.
   - **`port_vlan_filtering(ds, port, vlan_filtering, extack)`:**
     - При переходе в `vlan_filtering = 1`:
       - Удаляется общий bridge-VLAN (освобождается слот).
       - Включается `VCR0 |= BIT(port)` (аппаратный VLAN Ingress Filter — отбрасывание кадров с чужими VID на входе порта).
       - Активируются все VLAN-записи, добавленные через `port_vlan_add()` (access, trunk, hybrid).
     - **Важный нюанс с `ds->configure_vlan_while_not_filtering = true`:** в Linux 6.18 DSA нужно установить `ds->configure_vlan_while_not_filtering = true`, чтобы драйвер запоминал программную конфигурацию VLAN ещё до включения `vlan_filtering = 1` и корректно применял её в ASIC при переключении.

   - **Тегированные кадры и ограничения (как реализовано, на железе пока не проверено):**
     - Пока ни одного 802.1Q VLAN не настроено, в `VCR0` включён бит 31 (`En1QtagVIDignore`): VID входящего тега не выбирает VLAN, кадр относится к PVID порта. Иначе хост на `wan` мог бы тегом с внутренним VID попасть в LAN.
     - Если есть хотя бы один `vlan_filtering`-мост или `wan.X`, бит снимается и ingress filter включается на **всех** портах. Тегированные кадры на портах моста без `vlan_filtering` при этом отбрасываются.
     - Аппаратно коммутируются не более 3 мостов (`bridge.num` 1..3), следующий работает программно.
     - Один и тот же VID нельзя использовать в двух мостах или в мосту и на standalone-порту (`wan.20` и VLAN 20 в `br-lan`): таблица VLAN индексируется только по VID, драйвер вернёт `-EBUSY`. VID 4086–4094 зарезервированы.

3. **Access / Trunk / Hybrid порты (`port_vlan_add` / `port_vlan_del`):**
   - **Access-порт** (например, `lan1` с VLAN 10, флаги `PVID | UNTAGGED`):
     - В записи ASIC VLAN `vid=10`: `member_ports |= BIT(1) | BIT(5)`, `untag_ports |= BIT(1)`.
     - В `PVCR`: `PVID(1) = 10`.
     - В `VCR0`: бит 1 = 1 (drop любых других VID).
   - **Trunk-порт** (например, `lan4` с VLAN 10, 20, 30, без `UNTAGGED`):
     - В записях ASIC VLAN 10, 20, 30: `member_ports |= BIT(4) | BIT(5)`, `untag_ports &= ~BIT(4)`.
     - `PVID(4)` выставляется в неиспользуемый/заблокированный VID (например, 4095, которого нет в таблице VLAN, поэтому с `VCR0[4]=1` untagged-кадры на чистом trunk-порту будут отброшены аппаратно!).
   - **Hybrid-порт** (например, `lan3`: VLAN 10 `PVID | UNTAGGED`, VLAN 20 и 30 tagged):
     - VLAN 10: `member_ports |= BIT(3) | BIT(5)`, `untag_ports |= BIT(3)`, `PVID(3) = 10`.
     - VLAN 20, 30: `member_ports |= BIT(3) | BIT(5)`, `untag_ports &= ~BIT(3)`.
   - **CPU-порт (бит 5) во всех VLAN-aware записях:**
     - `untag_ports` для бита 5 = **0** (CPU всегда получает кадр с 802.1Q тегом, чтобы Linux bridge/VLAN-стек знал VID!).
     - В `ds->untag_bridge_pvid = false` (Linux bridge сам корректно обрабатывает PVID, если кадры от CPU-порта приходят тегированными с правильным VID). *На этапе реализации проверить поведение ASIC: добавляет ли ASIC 802.1Q тег при передаче на CPU-порт, если кадр пришёл untagged на access-порт и `untag_ports` для бита 5 = 0; если ASIC не вставляет тег на CPU-порт сам, то в `rtl8196e_ring_rx_poll()` достаточно вызвать `__vlan_hwaccel_put_tag(skb, htons(ETH_P_8021Q), ph->ph_vlanId)` — `ph->ph_vlanId` уже есть в RX-дескрипторе!*

4. **FDB (`port_fdb_add`, `port_fdb_del`, `port_fdb_dump`, `port_fast_age`) и STP (`port_stp_state_set`):**
   - **`port_stp_state_set(ds, port, state)`:** пишет в `PCRP0 + (port << 2)` поле `STP_PortST_MASK` (`3 << 4`):
     - `BR_STATE_DISABLED` → `0 << 4`
     - `BR_STATE_BLOCKING` / `BR_STATE_LISTENING` → `1 << 4`
     - `BR_STATE_LEARNING` → `2 << 4`
     - `BR_STATE_FORWARDING` → `3 << 4`
   - **`port_fdb_add(ds, port, addr, vid, db)`:** вычисляет `fid` по `vid` и добавляет статическую запись (`isStatic = 1`, `toCPU = 0`, `portmask = BIT(port)`) в L2-таблицу (256×4) через `rtl8196e_hw_l2_add_fwd_entry()` (добавив флаг `is_static`).
   - **`port_fdb_del()`:** ищет `(addr, fid)` и зануляет запись.
   - **`port_fdb_dump()`:** проходит по всем 1024 записям L2-таблицы через `rtl8196e_l2_read_entry()`, фильтрует валидные (`agingTime > 0 || isStatic`) с `portmask & BIT(port)`, и передаёт в `cb(mac, vid, is_static, data)`.
   - **`port_fast_age(ds, port)`:** проходит по L2-таблице и удаляет все динамические (`!isStatic`) записи, указывающие на `BIT(port)` (критично при link down, выходе из bridge и смене топологии STP!).
   - **Обязательные L2 toCPU записи:** MAC-адреса самого роутера (`br-lan`, `wan`, VLAN-интерфейсов) добавляются в L2-таблицу с `toCPU = 1` через `port_fdb_add` (для CPU-порта, `dsa_port_is_cpu`) / `host_fdb_add` в Linux 6.18!

---

## 5. Сохранение аппаратного NAT (`rtl8196e_hwnat.c`) без потери скорости

### 5.1. Как `rtl8196e_hwnat.c` работает сейчас
Сейчас (`rtl8196e_hwnat.c`) HW NAT жёстко привязан к двум netdev:
1. В `rtl8196e_hwnat_ctx` хранятся ровно два указателя: `lan_ndev` (`eth0`, жёстко `netif = 0`) и `wan_ndev` (`eth1`, жёстко `netif = 1`).
2. `rtl_dev_to_netif()` сравнивает `dev == lan_ndev` → 0, `dev == wan_ndev` → 1.
3. `rtl_flow_replace()` **отвергает** любые правила с `FLOW_DISSECTOR_KEY_VLAN` (строки 750–758) и действия `FLOW_ACTION_VLAN_POP` / `FLOW_ACTION_VLAN_PUSH` (строки 824–826).
4. `rtl_flow_replace()` хардкодит: SNAT только `in_netif == 0 && out_netif == 1`, DNAT только `in_netif == 1 && out_netif == 0` (строки 886, 942).
5. `rtl_resolve_l2()` ищет MAC получателя в L2-таблице по `fid = out_netif` (0 или 1) и при отсутствии добавляет запись с `portmask = lan_ports` или `wan_ports`.

### 5.2. Как Linux 6.18 `nf_flow_table` работает поверх DSA + Bridge + VLAN
Мы проверили прямо в исходниках `linux-6.18.68`:
1. **Привязка `TC_SETUP_FT`:** В `net/dsa/user.c:1738-1759` вызов `ndo_setup_tc(user_dev, TC_SETUP_FT, type_data)` для **любого** DSA user-порта (`wan`, `lan1`..`lan4`) **автоматически делегируется** в `conduit->netdev_ops->ndo_setup_tc(conduit, TC_SETUP_FT, type_data)`!
   - То есть `rtl8196e_hwnat_setup_tc()` на conduit `eth0` продолжит получать `FLOW_BLOCK_BIND` / `FLOW_CLS_REPLACE` / `DESTROY` / `STATS` от `nftables` / `fw4` без каких-либо патчей ядра!
2. **Резолв пути (`nf_flow_table_path.c:115-155` и `dsa_user_fill_forward_path`):**
   - Когда пакет идёт, например, `lan1 → br-lan (VLAN 10) → routing+SNAT → wan.20 → wan`, ядро раскручивает стек устройств и передаёт в `FLOW_CLS_REPLACE`:
     - `ingress_ifindex` = ifindex физического DSA user-порта (`lan1`, порт 1),
     - `FLOW_DISSECTOR_KEY_VLAN` (если вход тегированный, например `wan.20` или trunk `lan1`),
     - `FLOW_ACTION_VLAN_POP` / `FLOW_ACTION_VLAN_PUSH` (`nf_flow_table_offload.c:725,747`),
     - `FLOW_ACTION_MANGLE` (dst MAC, src/dst IP, src/dst port),
     - `FLOW_ACTION_REDIRECT` → `act->dev` = исходящий DSA user-порт (`wan`, порт 0)!

### 5.3. Какие конкретно изменения нужны в `rtl8196e_hwnat.c` для DSA + VLAN

Чтобы HW NAT работал на **полной wire-speed (~94 Мбит/с при ~0–5% CPU)** во всех сценариях (`lan1↔wan`, `br-lan.10↔wan`, `br-lan.10↔wan.20`, inter-VLAN L3 routing `br-lan.10↔br-lan.20`):

1. **Динамический аллокатор таблицы NETIF (0..7) вместо хардкода `0=LAN / 1=WAN`:**
   - В ASIC RTL8197D таблица `NETIF` имеет **8 записей** (`0..7`). Каждая запись привязывается к **(MAC роутера, VID, MTU)** с включённым `NETIF_EN_HW_ROUTE`.
   - При появлении L3-потока в `rtl_flow_replace()`:
     - Определяется входной DSA-порт `in_port = dsa_user_to_port(in_dev)->index` и входной `in_vid`:
       - если в правиле есть `FLOW_DISSECTOR_KEY_VLAN` → `in_vid = vlan.key->vlan_id`;
       - иначе → `in_vid = pvid(in_port)` из таблицы состояний DSA-свитча!
     - Аналогично определяется выходной DSA-порт `out_port = dsa_user_to_port(out_dev)->index` и выходной `out_vid`:
       - если в actions есть `FLOW_ACTION_VLAN_PUSH` → `out_vid = act->vlan.vid`;
       - иначе → `out_vid = pvid(out_port)`!
     - `rtl_netif_get_or_alloc(vid, router_mac, mtu)` находит или выделяет слот `0..7` в `RTL8196E_TBL_NETIF` с `NETIF_EN_HW_ROUTE = 1` (и refcount).
     - **Важнейший бонус ASIC RTL865xC:** сам свитч при аппаратной L3/L4-маршрутизации между `in_netif (in_vid)` и `out_netif (out_vid)` **автоматически** снимает входящий 802.1Q тег (или берёт PVID) и ставит исходящий `out_vid` (tagged или untagged — согласно `untag_ports` в таблице VLAN для `out_vid` и `out_port`)! Поэтому `FLOW_ACTION_VLAN_POP` и `FLOW_ACTION_VLAN_PUSH` ложатся на ASIC **нативно, без участия CPU**!

2. **Снятие жёсткой проверки `in_netif == 0 && out_netif == 1`:**
   - Вместо сравнения индексов `0` и `1`, SNAT разрешается для любой пары `in_netif != out_netif` (где `in_netif` помечается `internal = true` в `L3_ROUTE`, а `out_netif` используется в `NEXT_HOP`), а DNAT — для обратного направления.
   - Для чистого inter-VLAN L3 routing (без SNAT/DNAT, например `br-lan.10 ↔ br-lan.20`) — можно также поддержать `RTL_FLOW_ROUTE` (через `L3_ROUTE` + `ARP` без NAPT-записи, в `rtl8196e_hwnat.c` enum `RTL_FLOW_ROUTE` уже предусмотрен!).

3. **Точный `rtl_resolve_l2()` с per-port маской:**
   - Сейчас `rtl_resolve_l2()` при промахе пишет в L2-таблицу всю маску `lan_ports = 0x1e`.
   - С DSA мы знаем **точный выходной физический порт** `out_port` из `FLOW_ACTION_REDIRECT` (`act->dev`) и точный `fid = vlan_to_fid(out_vid)`! Значит, L2-запись пишется строго с `portmask = BIT(out_port)` и правильным `fid`.

4. **Разрешение `FLOW_DISSECTOR_KEY_VLAN`, `FLOW_ACTION_VLAN_POP`, `FLOW_ACTION_VLAN_PUSH` в `rtl_flow_replace()`:**
   - Добавить `BIT_ULL(FLOW_DISSECTOR_KEY_VLAN)` в маску разрешённых ключей (строка 750), с проверкой `vlan_tpid == ETH_P_8021Q` (один тег, не QinQ).
   - Обработать `FLOW_ACTION_VLAN_POP` (игнорировать, т.к. ASIC сам переводит кадр в `out_vid`) и `FLOW_ACTION_VLAN_PUSH` (взять `out_vid = act->vlan.vid`).
   - В `rtl_hwnat_block_cb()` передавать `in_dev` не от conduit, а из `meta.key->ingress_ifindex` (`dev_get_by_index_rcu`), т.к. `TC_SETUP_FT` привязан к conduit `eth0`, а `ingress_ifindex` в правиле указывает на конкретный DSA user-порт (`lan1`..`lan4` или `wan`)! **Это ключевая деталь**, без которой `rtl_flow_replace()` отбрасывал бы все правила на строке 745 (`meta.key->ingress_ifindex != in_dev->ifindex`)!

5. **Проверка `bridge_vlan_filtering` + `fw4` flow offload:**
   - В OpenWrt `99-rtl8197d-flow-offload` включает `flow_offloading='1'`; `flow_offloading_hw='0'` до проверки на устройстве, для тестов HW NAT включить вручную.
   - В `fw4` (nftables) `flowtable ft` привязывается к устройствам зон (`br-lan`, `wan`, `br-lan.10`, `wan.20`). Ядро рекурсивно спускается до нижних DSA-портов (`lan1..lan4`, `wan`) и вызывает `dsa_user_setup_tc(..., TC_SETUP_FT, ...)` → `rtl8196e_hwnat_setup_tc()`.

---

## 6. Поэтапный план реализации (Milestones)

### Этап 1: Базовый DSA-каркас + Conduit + 5 портов + PHY/Link (без VLAN filtering и HW NAT)
- Выделить общий слой доступа к железу (`rtl8196e_hw.c`, `rtl8196e_ring.c`) и conduit-драйвер (`eth0`).
- Реализовать `tag_rtl8196e.c` (`DSA_TAG_PROTO_RTL8196E`): RX через `METADATA_HW_PORT_MUX` (zero-copy), TX через 4B trailer (zero-copy, снимается в `rtl8196e_start_xmit`).
- Зарегистрировать `dsa_switch` (5 user-портов 0..4 + CPU-порт 5) и `mii_bus` поверх `MDCIOCR`/`MDCIOSR` для `phylink`.
- Поднять лимит TX-длины в `rtl8196e_ring_tx_submit()` с `1518` до `1600`.
- Обновить DTS для Smart Box One (и DIR-815/AC) и N300: описать `mdio` и `ports` (`wan`, `lan1`..`lan4`, `cpu`).
- Верифицировать регистры аппаратных MIB-счётчиков (`SWCORECNR` / `MIB_COUNTER_BASE`) на живом стенде и подключить `get_ethtool_stats`.
- **Критерий готовности:** в системе видны `eth0` (conduit), `wan`, `lan1`..`lan4`; `ethtool` и LuCI Port status показывают статус/скорость/дуплекс каждого из 5 портов; ping/iperf3 работают на каждом standalone-порту; полная L2-изоляция между standalone-портами.

### Этап 2: Bridge offload, STP, FDB и VLAN filtering (Access / Trunk / Hybrid)
- Реализовать `port_bridge_join/leave`, `port_stp_state_set`, `port_fdb_add/del/dump`, `port_fast_age`.
- Реализовать менеджер 16-записной таблицы VLAN ASIC и 4 FID (динамическое выделение/освобождение слотов, `-ENOSPC` на 17-м VLAN, `VCR0` ingress filter, `PVCR` PVID).
- Реализовать `port_vlan_filtering`, `port_vlan_add/del` с поддержкой access, trunk, hybrid и 802.1Q поверх standalone-портов (`wan.20`).
- Проверить тегирование на CPU-порт (аппаратное vs `__vlan_hwaccel_put_tag` из `ph->ph_vlanId`).
- **Критерий готовности:** аппаратная коммутация `lan1 ↔ lan2` ~94 Мбит/с при ~0% CPU; все сценарии access/trunk/hybrid, FDB roaming и лимит 16 VLAN проходят тесты.

### Этап 3: Интеграция HW NAT (`rtl8196e_hwnat.c`) с DSA и VLAN
- Перевести `rtl8196e_hwnat.c` на динамический аллокатор 8 записей `NETIF` по `(vid, router_mac)`.
- В `rtl_hwnat_block_cb()` резолвить `in_dev` через `meta.key->ingress_ifindex`, извлекать `in_port`/`out_port` через `dsa_user_to_port()`.
- Поддержать `FLOW_DISSECTOR_KEY_VLAN`, `FLOW_ACTION_VLAN_POP`, `FLOW_ACTION_VLAN_PUSH` и L3 inter-VLAN routing (`RTL_FLOW_ROUTE`).
- Обновить `rtl8196e_hwnat_reprogram()` при deep-reset свитча (чтобы восстанавливались и DSA VLAN/FDB, и таблицы HW NAT).
- **Критерий готовности:** wire-speed ~94 Мбит/с при минимальном CPU на `lan1 ↔ wan`, `br-lan.10 ↔ wan`, `br-lan.10 ↔ wan.20`, без регрессии относительно текущего `eth0/eth1` драйвера.

### Этап 4: Миграция OpenWrt, пересборка `vermagic` и регрессионный прогон
- Включить в конфиге ядра `CONFIG_NET_DSA=y`, `CONFIG_NET_DSA_TAG_RTL8196E=y`, `CONFIG_PHYLINK=y`, `CONFIG_FIXED_PHY=y`.
- Обновить `base-files/etc/board.d/02_network`:
  ```sh
  ucidef_set_interfaces_lan_wan "lan1 lan2 lan3 lan4" "wan"
  ```
  (MAC-адреса: `lan` = `base_mac`, `wan` = `base_mac + 1`).
- Проверить `base-files/etc/hotplug.d/iface/99-rtl8197d-fw4-lan` и `99-rtl8197d-flow-offload`.
- **Обязательно:** полная пересборка ядра и всех `kmod-*` (смена `vermagic` из-за `CONFIG_NET_DSA`), обновление репозитория пакетов и полный прогон тест-матрицы + многочасовой soak-тест.

---

## 7. План тестового стенда с управляемым свитчом

### 7.1. Физическая топология
```
  ┌───────────────────────────────────────────┐
  │ test-host (netns: smartbox, NIC: enp2s0)  │  ← wlp3s0 НЕ ТРОГАЕМ!
  │ 802.1Q Trunk (VLAN 100..104, 10, 20, 30…) │
  └─────────────────────┬─────────────────────┘
                        │ Port 8 (Trunk: ALL test VLANs tagged)
  ┌─────────────────────┴─────────────────────┐
  │     Управляемый L2 свитч (8+ портов)      │
  └──┬──────┬──────┬──────┬──────┬────────────┘
     │P1    │P2    │P3    │P4    │P5
     │      │      │      │      │
  ┌──┴──┬───┴──┬───┴──┬───┴──┬───┴──┐
  │ wan │ lan1 │ lan2 │ lan3 │ lan4 │   ← Beeline Smart Box One
  └─────┴──────┴──────┴──────┴──────┘
```

### 7.2. Практичная схема VLAN на управляемом свитче (без QinQ-боли)

Вместо сложного QinQ на бюджетном свитче лучше использовать **двухрежимную схему с преднастроенными профилями портов** (всего 1 транк `P8 ↔ test-host` + 5 портов `P1..P5 ↔ Smart Box One`):

#### Режим A — «5 независимых хостов» (по умолчанию для базовых, L2, standalone, FDB и untagged HW NAT тестов)
Каждый порт роутера подключён к отдельному access-порту управляемого свитча со своим уникальным транспортным VLAN:

| Порт свитча | Порт роутера | Режим порта свитча | VLAN на свитче | Интерфейс в `test-host` (отдельные netns!) | Подсеть для тестов |
|---|---|---|---|---|---|
| **P1** | `wan` | Access | **VLAN 100** (PVID 100, untagged) | `enp2s0.100` в `netns sb-wan` | `10.100.0.2/24` (роутер `.1`) |
| **P2** | `lan1` | Access | **VLAN 101** (PVID 101, untagged) | `enp2s0.101` в `netns sb-lan1` | `192.168.1.101/24` |
| **P3** | `lan2` | Access | **VLAN 102** (PVID 102, untagged) | `enp2s0.102` в `netns sb-lan2` | `192.168.1.102/24` |
| **P4** | `lan3` | Access | **VLAN 103** (PVID 103, untagged) | `enp2s0.103` в `netns sb-lan3` | `192.168.1.103/24` |
| **P5** | `lan4` | Access | **VLAN 104** (PVID 104, untagged) | `enp2s0.104` в `netns sb-lan4` | `192.168.1.104/24` |
| **P8** | `test-host` | Trunk | **VLAN 100..104** (all tagged) | `enp2s0` (в `netns smartbox` или root, субинтерфейсы перенесены в `sb-*`) | — |

**Почему Режим A идеален:**
- На управляемом свитче VLAN 100..104 полностью изолированы друг от друга — трафик между `sb-lan1` и `sb-lan2` **физически обязан** пройти через Smart Box One!
- `test-host` через 5 изолированных network namespaces (`sb-wan`, `sb-lan1`..`sb-lan4`) с уникальными MAC-адресами полностью имитирует 5 физических компьютеров.
- Можно гонять `iperf3` одновременно между `sb-lan1 ↔ sb-lan2` (L2 offload) и `sb-lan3 ↔ sb-wan` (HW NAT) с одного `test-host`!

#### Режим B — «VLAN Filtering / Trunk / Hybrid / Tagged WAN» (для тестов категорий 4, 6, 7)
Меняем конфигурацию только на портах `P1, P4, P5` управляемого свитча (и добавляем VLAN 10, 20, 30, 40..56 на транк `P8`):

| Порт свитча | Порт роутера | Режим порта свитча | VLAN на свитче | Что тестируем |
|---|---|---|---|---|
| **P1** | `wan` | Hybrid / Trunk | PVID 100 (untagged) + **VLAN 20** (tagged) | `wan` (untagged) и `wan.20` (tagged WAN + HW NAT) |
| **P2** | `lan1` | Access | **VLAN 101** (untagged) | Access-порт роутера (PVID 10 на роутере; свитч лишь доставляет untagged-кадр к `sb-lan1`) |
| **P3** | `lan2` | Access | **VLAN 102** (untagged) | Access-порт роутера (PVID 10 или PVID 20 на роутере) |
| **P4** | `lan3` | Hybrid | PVID 103 (untagged) + **VLAN 20, 30** (tagged) | Hybrid-порт роутера (native untagged VLAN 10 + tagged 20, 30) |
| **P5** | `lan4` | Trunk | **VLAN 10, 20, 30, 40..56** (all tagged) | Trunk-порт роутера + тест лимита 16 VLAN в ASIC! |
| **P8** | `test-host` | Trunk | **VLAN 100..104, 10, 20, 30, 40..56** (all tagged) | Хосты в `sb-vlan10`, `sb-vlan20`, `sb-vlan30`, `sb-wan20` и т.д. |

> **Важное правило безопасности сети `test-host`:** весь стенд изолирован внутри `enp2s0` и отдельных netns (`sb-*`), интерфейс `wlp3s0` и default route хоста `test-host` никогда не затрагиваются.

---

## 8. Матрица тестов

### Категория 1: Базовые порты, PHY, маппинг, скорость/дуплекс и счётчики

| ID | Тест | Методика | Критерий PASS | Критерий FAIL |
|---|---|---|---|---|
| **T1.1** | Физический маппинг `wan`, `lan1`..`lan4` | Поочерёдно `admin down/up` портов P1..P5 на управляемом свитче; проверка `ip link`, `dmesg`, LuCI Port status | Ровно нужный интерфейс (`wan` для P1, `lan1`.. `lan4` для P2..P5) переходит в `NO-CARRIER` / `LOWER_UP` | Перепутаны номера портов или реагируют несколько интерфейсов сразу |
| **T1.2** | `ethtool` и LuCI Port status | `ethtool wan lan1..lan4` + проверка UI **Status → Overview** | Видны все 5 портов, корректный `Link detected`, `Speed: 100Mb/s`, `Duplex: Full` | Неверная скорость/дуплекс, ошибки ioctl или отображаются только 2 порта |
| **T1.3** | Принудительные режимы 10/100 Full/Half | На свитче поочерёдно выставить 100F, 100H, 10F, 10H на P2; проверка `ethtool lan1` и `ping` + `iperf3` | `ethtool` отражает реальный режим (`10Mb/s Half` и т.д.), пакеты идут без потерь (на 10M ~9.4 Мбит/с) | Линк не поднимается, неверный speed/duplex в `PSRPx` или массовые CRC-ошибки |
| **T1.4** | Per-port счётчики (SW + HW MIB) | Отправить ровно 1000 пакетов (`ping -c 1000 -s 1000`) в каждый порт; проверить `ip -s link` и `ethtool -S` | Счётчики растут строго на целевом порту (разница ≥ 1000 pkt), на остальных 4 портах = 0 (кроме broadcast) | Счётчики не растут, растут на чужом порту или переполняются/обнуляются |

### Категория 2: Standalone-изоляция портов (L2 Leak Test)

| ID | Тест | Методика | Критерий PASS | Критерий FAIL |
|---|---|---|---|---|
| **T2.1** | Изоляция unicast/broadcast между standalone-портами | Убрать `lan1` и `lan2` из `br-lan`; назначить `sb-lan1` = `10.99.1.1/24`, `sb-lan2` = `10.99.1.2/24`; запустить `arping`, `ping` и raw broadcast (scapy/nping) с `sb-lan1`, слушать `tcpdump` на `sb-lan2` | **0 пакетов** просочилось на `sb-lan2` (ни ARP, ни broadcast, ни unicast) | Любой кадр с `lan1` виден на `lan2` |
| **T2.2** | Независимая работа standalone-портов с CPU | Назначить роутеру IP на standalone `lan1` и `lan2` (разные подсети), проверить `ping` и `iperf3` от `sb-lan1` и `sb-lan2` к роутеру | Оба порта отвечают на свои IP, `iperf3` к CPU стабилен, 0 потерь | Нет ответа или трафик уходит не в тот порт |

### Категория 3: L2 Bridge Offload (аппаратная коммутация)

| ID | Тест | Методика | Критерий PASS | Критерий FAIL |
|---|---|---|---|---|
| **T3.1** | Wire-speed L2 switching `lan1 ↔ lan2` | `lan1..lan4` в `br-lan` (`vlan_filtering=0`), `iperf3 -t 30` между `sb-lan1` и `sb-lan2` (TCP и UDP, в обе стороны + `--bidir`); параллельно `mpstat`/`top` и `tcpdump -i eth0` на роутере | Пропускная способность **≥ 93 Мбит/с** (TCP), загрузка CPU роутера **≤ 3%** (idle ≥ 97%), в `tcpdump -i eth0` после обучения MAC **0 транзитных пакетов** | Скорость < 90 Мбит/с, высокая загрузка CPU (трафик идёт через CPU), или транзитные кадры видны на `eth0` |
| **T3.2** | Одновременный L2 на двух парах (`lan1↔lan2` + `lan3↔lan4`) | Два параллельных `iperf3` между `sb-lan1↔sb-lan2` и `sb-lan3↔sb-lan4` | Обе пары выдают **≥ 93 Мбит/с** одновременно (~186 Мбит/с суммарно), CPU ≤ 5% | Деградация скорости или взаимное влияние потоков |

### Категория 4: VLAN Filtering (Access, Trunk, Hybrid, граничный лимит 16 VLAN)

| ID | Тест | Методика | Критерий PASS | Критерий FAIL |
|---|---|---|---|---|
| **T4.1** | Access-порты и изоляция VLAN | Включить `vlan_filtering=1` на `br-lan`; `lan1, lan2` = access VLAN 10 (`PVID UNTAGGED`), `lan3` = access VLAN 20. Проверить `ping`/`iperf3` `lan1↔lan2` и `lan1↔lan3` | `lan1↔lan2` = **≥ 93 Мбит/с** (HW L2, CPU ≤ 3%); `lan1↔lan3` = **0% прохождения** (полная L2-изоляция) | Протечка между VLAN 10 и 20 или потеря HW-коммутации |
| **T4.2** | Ingress filter (drop чужих тегов на access-порту) | С `sb-lan1` (временно переведя P2 свитча в trunk) отправить 802.1Q кадр с VID 20 в access-порт `lan1` (VLAN 10) | Кадр **отброшен аппаратно** (не виден на `lan3` и на CPU) | Кадр с чужим VID 20 проник в VLAN 20 |
| **T4.3** | Trunk-порт (несколько VLAN, tagged egress) | `lan4` = trunk (VLAN 10, 20, 30 tagged); `lan1` = access VLAN 10; `lan2` = access VLAN 20. Проверить `sb-vlan10 ↔ sb-lan1` и `sb-vlan20 ↔ sb-lan2` | Обе пары работают на wire-speed **≥ 93 Мбит/с** (CPU ≤ 3%), на P5 свитча кадры выходят строго с правильными 802.1Q тегами 10/20, untagged на `lan4` отбрасываются | Теги теряются/подменяются или падает скорость |
| **T4.4** | Hybrid-порт (native untagged + tagged) | `lan3` = hybrid (VLAN 10 `PVID UNTAGGED`, VLAN 20 и 30 tagged). Проверить трафик из `sb-lan3` (untagged → VLAN 10) и `sb-lan3.20` (tagged → VLAN 20) одновременно | Оба VLAN работают одновременно без перекрёстных утечек, untagged egress для VLAN 10, tagged egress для VLAN 20/30 | Двойное тегирование, потеря native VLAN или пропадание tagged VLAN |
| **T4.5** | Граничное число VLAN (аппаратный лимит 16) | На trunk `lan4` последовательно добавлять VLAN 10, 11, ..., 25 (до заполнения 16 слотов с учётом standalone `wan`), затем попытаться добавить ещё один | Первые 15 (или 16 при всех портах в bridge) добавляются и работают; попытка добавить сверх лимита **чисто возвращает `-ENOSPC`** (extack-сообщение), существующие VLAN не ломаются; после удаления одного VLAN новый добавляется успешно | Перезапись чужого VLAN, kernel panic/oops или тихий сбой |

### Категория 5: FDB, MAC Learning, Roaming и Flooding

| ID | Тест | Методика | Критерий PASS | Критерий FAIL |
|---|---|---|---|---|
| **T5.1** | Динамическое обучение и `bridge fdb show` | Послать трафик с `sb-lan1` и `sb-lan2`; выполнить `bridge fdb show dev lan1` / `lan2` | MAC-адреса `sb-lan1` и `sb-lan2` отображаются на правильных портах и в правильных VLAN | `bridge fdb show` пуст или показывает неверные порты |
| **T5.2** | MAC Roaming (переезд MAC с `lan1` на `lan2`) | Идёт постоянный `ping`/`iperf3` от `sb-lan3` к MAC `02:aa:bb:cc:dd:ee` на `lan1`; затем этот MAC переносится на `lan2` (с gratuitous ARP или обычным кадром) | Переключение происходит за **< 100 мс** (1–2 пакета), `bridge fdb show` сразу показывает новый порт `lan2` | Залипание старой записи до истечения aging timeout (300с) |
| **T5.3** | Aging и `port_fast_age` при link down | Опустить линк P2 на свитче; проверить `bridge fdb show dev lan1` | Динамические MAC на `lan1` исчезают немедленно (`port_fast_age`), статические (если были) — остаются | Старые динамические MAC висят после link down |
| **T5.4** | Статические FDB и ограничение flood рамками VLAN | Добавить статическую FDB-запись `bridge fdb add ... dev lan2 master static`; послать unknown unicast / broadcast / multicast в VLAN 10 | Статическая запись переживает aging; flood идёт **только** в порты VLAN 10 и не попадает в VLAN 20 | Flood уходит в чужой VLAN или статическая запись пропадает |

### Категория 6: L3 Inter-VLAN Routing и Firewall

| ID | Тест | Методика | Критерий PASS | Критерий FAIL |
|---|---|---|---|---|
| **T6.1** | Inter-VLAN маршрутизация `br-lan.10 ↔ br-lan.20` | Создать на роутере `br-lan.10` (`10.10.0.1/24`) и `br-lan.20` (`10.20.0.1/24`); `sb-lan1` в VLAN 10, `sb-lan2` в VLAN 20; запустить `ping` и `iperf3` | Маршрутизация работает, корректные правила `fw4` применяются (при запрете в firewall трафик режется, при разрешении — проходит; при включённом L3 offload — ≥ 90 Мбит/с) | Пакеты не маршрутизируются, теряется 802.1Q тег или не работает firewall |
| **T6.2** | `tcpdump` на `br-lan.10` / `lan1` | Снять дамп при software routing (до offload) | Видны корректные IP/MAC/VLAN заголовки без мусора и дублей | Битые заголовки, лишний 4B trailer в дампе |

### Категория 7: Аппаратный NAT (`rtl8196e_hwnat`) поверх DSA

| ID | Тест | Методика | Критерий PASS | Критерий FAIL |
|---|---|---|---|---|
| **T7.1** | HW NAT untagged `lan1 ↔ wan` (baseline vs `eth0/eth1`) | `iperf3 -t 60` (TCP и UDP, upload/download/`--bidir`) между `sb-lan1` и `sb-wan`; контроль `/proc/rtl8196e_hwnat`, `mpstat` | **≥ 93 Мбит/с** TCP (без регрессии vs текущий драйвер), CPU роутера **≤ 10%**, счётчики `stat_add_ok` и `stat_hw_hits` в `/proc/rtl8196e_hwnat` растут | Скорость падает до SW NAT (~30–50 Мбит/с), CPU ~100%, `stat_add_unsup` растёт |
| **T7.2** | HW NAT с VLAN на LAN (`br-lan.10 ↔ wan`) | `br-lan` с `vlan_filtering=1`, `lan1` = access VLAN 10, `lan4` = trunk VLAN 10; `iperf3` от `sb-lan1` и `sb-vlan10` к `sb-wan` | **≥ 93 Мбит/с**, CPU **≤ 10%**, корректный SNAT/DNAT и `stat_hw_hits` > 0 | Отказ offload (`-EOPNOTSUPP`) из-за VLAN |
| **T7.3** | HW NAT с VLAN на обоих плечах (`br-lan.10 ↔ wan.20`) | WAN настроен на `wan.20` (P1 свитча в trunk VLAN 20); `iperf3` `sb-lan1 ↔ sb-wan20` | **≥ 93 Мбит/с**, CPU **≤ 10%**, на P1 свитча трафик идёт строго с VID 20, на P2 — untagged | Нет offload, пропажа тега на WAN или утечка нативного VLAN |
| **T7.4** | Параллельные потоки и корректное удаление (aging / `DESTROY`) | 20 параллельных TCP-потоков `iperf3 -P 20`, затем остановка и проверка `/proc/rtl8196e_hwnat` через 60с | Все потоки offload-ятся, после закрытия записи чисто удаляются (`stat_del_ok`, утечек слотов NAPT/ARP/NextHop/ExtIP нет) | Утечка записей в ASIC-таблицах или зависание соединений |

### Категория 8: Негативные, MTU, стресс- и soak-тесты

| ID | Тест | Методика | Критерий PASS | Критерий FAIL |
|---|---|---|---|---|
| **T8.1** | MTU 1500 + 802.1Q (1518 B) и PPPoE+VLAN (1508 B → 1526 B) | `ping -M do -s 1472` (1500B IP) и `-s 1480` (при MTU 1508) через trunk/access/HW NAT | 0% потерь, `rx_bad_len = 0`, `tx_bad_len = 0` в `ethtool -S eth0` | Дропы крупных пакетов, рост `tx_bad_len` / `rx_bad_len` |
| **T8.2** | Флап линка под нагрузкой | Во время активного `iperf3` (`lan1↔wan` + `lan2↔lan3`) 20 раз сделать down/up P1 и P2 на свитче с паузой 3с | Трафик автоматически восстанавливается после каждого up, 0 kernel warnings/oops, нет зависания DMA-колец | Зависание TX/RX колец, `swcore_deep_reset` без восстановления, kernel panic |
| **T8.3** | Перезагрузка и `sysupgrade` | `reboot` 5 раз подряд + тестовый `sysupgrade` с сохранением конфигурации | После каждого старта все 5 портов, `br-lan`, VLAN и HW NAT поднимаются автоматически | Пропадание интерфейсов, рассинхрон конфига `02_network` |
| **T8.4** | Многочасовой комбинированный Soak-тест (4–8 часов) | Одновременно: (1) L2 offload `lan1↔lan2`, (2) inter-VLAN `br-lan.10↔br-lan.20`, (3) HW NAT `br-lan.10↔wan.20`, (4) периодические ARP/DHCP/ping к CPU | 0 kernel warnings/oops, `MemFree` / `slab` стабильны (нет утечек памяти), 0 дропов на кольцах (`rx_alloc_fail=0`, `tx_ring_full=0`, `swcore_deep_reset=0`), стабильная скорость на всём интервале | Деградация скорости, рост потребления RAM, kernel warn/oops или сбросы свитча |
