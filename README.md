<div align="center">

<img src="res/public/Throne.png" width="128" alt="AmneThron logo">

# AmneThron

**Cross-platform Qt desktop proxy client, powered by [sing-box](https://github.com/SagerNet/sing-box)**

[![Release](https://img.shields.io/github/v/release/gravitolet/amnethron?style=flat-square&label=release&color=2F80ED)](https://github.com/gravitolet/amnethron/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/gravitolet/amnethron/total?style=flat-square&logo=github&label=downloads)](https://github.com/gravitolet/amnethron/releases)
[![Stars](https://img.shields.io/github/stars/gravitolet/amnethron?style=flat-square&logo=github&label=stars)](https://github.com/gravitolet/amnethron/stargazers)
[![License](https://img.shields.io/github/license/gravitolet/amnethron?style=flat-square&color=6E7781)](LICENSE)
[![Telegram](https://img.shields.io/badge/Telegram-@ThroneProj-26A5E4?style=flat-square&logo=telegram&logoColor=white)](https://t.me/ThroneProj)
[![Sponsor](https://img.shields.io/badge/Sponsor-Throne-EA4AAA?style=flat-square&logo=githubsponsors&logoColor=white)](#supporting-throne)

</div>

AmneThron — версия [Throne](https://github.com/throneproj/Throne) для Windows 10 и 11 x64. В ней есть выбор серверов для автопереключения, периодические замеры скорости и защита локальных профилей средствами Windows.

## Установка

Скачайте установщик [последней версии AmneThron](https://github.com/gravitolet/amnethron/releases/latest). Перед обновлением сохраните резервную копию настроек. При обновлении с версии 0.1.18 используйте прежний режим установки и ту же учётную запись Windows. Имя файла приложения остаётся `Throne.exe`.

## Supported protocols

- SOCKS
- HTTP(S)
- Shadowsocks
- Trojan
- VMess
- VLESS
- TUIC
- Hysteria
- Hysteria2
- AnyTLS
- Mieru
- Snell
- NaïveProxy
- TrustTunnel
- ShadowTLS
- WireGuard
- AmneziaWG
- MASQUE (Cloudflare WARP)
- MASQUE IP (RFC 9484 CONNECT-IP, e.g. 3x-ui)
- SSH
- DNSTT / VayDNS
- MasterDNS
- Xray VLESS (XHTTP/XDRIVE)
- OpenVPN/OpenConnect
- IKEv2
- SSTP
- Custom Outbound (Both sing-box and Xray)
- Custom Config (Both sing-box and Xray)
- Chaining outbounds
- Extra Core

## Subscription Formats

Various formats are supported, including share links, various JSON representation of sing-box configs, and v2rayN link format as well as limited support for Shadowsocks and Clash formats.

Deep links are also supported, read the [documentation](https://throneproj.github.io/advanced/deeplinks/) for more information.

## Supporting Throne

If Throne is useful to you, you can support its development through [GitHub Sponsors](https://github.com/sponsors/Mahdi-zarei) or with a crypto donation to one of these addresses:

| Coin | Network | Address |
|:--|:--|:--|
| **USDT** · **TRX** | TRON (TRC20) | `THR2gbWMaTZh8ACk3VYAAyNRVffvdTRikj` |
| **USDT** · **USDC** | BNB Smart Chain (BEP20) · Ethereum (ERC20) | `0x7c2dF1867f5AaEE807a835fB3c55E4de4507888A` |
| **XMR** | Monero | `4AYwwN8qMQCSUb3XfwzfrLNPMHfDme6U7CmNtQY4idCF8GtHHLG68VA3iZK867ypuKFr8J7CjXiJ96eFUA2T6aLVRUbgY3A` |

## Credits

- [SagerNet/sing-box](https://github.com/SagerNet/sing-box)
- [XTLS/Xray-core](https://github.com/xtls/xray-core)
- [Qv2ray](https://github.com/Qv2ray/Qv2ray)
- [Qt](https://www.qt.io/)
- [simple-protobuf](https://github.com/tonda-kriz/simple-protobuf)
- [fkYAML](https://github.com/fktn-k/fkYAML)
- [quirc](https://github.com/dlbeer/quirc)
- [srombauts/sqlitecpp](https://github.com/srombauts/sqlitecpp)
- Service logos: [Simple Icons](https://github.com/simple-icons/simple-icons), [theSVG](https://github.com/glincker/thesvg) and [selfh.st/icons](https://github.com/selfhst/icons) (CC BY 4.0)
