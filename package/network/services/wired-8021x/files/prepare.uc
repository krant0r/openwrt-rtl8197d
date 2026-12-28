// Reads /etc/config/wired8021x, writes the files for hostapd and wpa_supplicant, and marks the
// protected ports in /etc/config/network.
//
// The mark is "option auth 1" of a device. netifd then keeps the port out of its bridge until
// somebody sets auth_status, and takes it out again when the link is lost. The port stays in the
// list of the bridge. So a port is closed at boot and also when this package does not run.
'use strict';

import * as fs from 'fs';
import { cursor } from 'uci';
import { openlog, syslog, LOG_PID, LOG_DAEMON, LOG_ERR, LOG_WARNING } from 'log';

const RUN = '/var/run/wired-8021x';
const release = ARGV[0] == 'release';

openlog('wired-8021x', LOG_PID, LOG_DAEMON);

// Its own directory for changes, not to commit what somebody else has not saved yet
fs.mkdir(`${RUN}/uci`, 0700);
const uci = cursor(null, `${RUN}/uci`);

function list(value) {
	return type(value) == 'array' ? value : split(trim(value ?? ''), /[ \t]+/);
}

function write_secret(name, lines) {
	const path = `${RUN}/${name}`;
	const file = fs.open(`${path}.new`, 'w', 0600);
	if (!file)
		die(`cannot write ${path}: ${fs.error()}`);
	file.write(join('\n', lines) + '\n');
	file.close();
	fs.chmod(`${path}.new`, 0600);
	fs.rename(`${path}.new`, path);
	return path;
}

// A line break would add a setting of its own to the file
function bad_text(section, names) {
	for (let name in names)
		if (match(section[name] ?? '', /[[:cntrl:]]/))
			return `${name} has a control character`;
}

function bad_ifname(name) {
	if (!match(name ?? '', /^[A-Za-z0-9_.-]{1,15}$/) || name == '.' || name == '..')
		return 'no valid interface name';
	if (!fs.access(`/sys/class/net/${name}`))
		return `there is no interface ${name}`;
}

function number(value, fallback, min, max) {
	value = trim(value ?? '');
	if (value == '')
		return fallback;
	if (!match(value, /^[0-9]{1,9}$/) || +value < min || +value > max)
		return null;
	return +value;
}

// ---- What the network config says ----

const bridges = {};
const vlan_bridges = {};
const used = {};
const net_device = {};

uci.load('network');
uci.foreach('network', 'device', (s) => {
	if (s.type == 'bridge' && s.name)
		bridges[s.name] = list(s.ports);
});
uci.foreach('network', 'bridge-vlan', (s) => {
	if (s.device)
		vlan_bridges[s.device] = true;
});
uci.foreach('network', 'interface', (s) => {
	for (let dev in list(s.device ?? s.ifname)) {
		used[dev] ??= s['.name'];
		net_device[s['.name']] ??= dev;
	}
});

// ---- Clients ----

const EAP = {
	PEAP: { password: true, phase2: 'MSCHAPV2' },
	TTLS: { password: true, phase2: 'PAP' },
	TLS: { cert: true },
	MD5: { password: true },
};
const clients = {};

function client_error(s) {
	const eap = EAP[uc(s.eap ?? 'PEAP')];
	let err = bad_ifname(s.ifname) ??
		bad_text(s, [ 'identity', 'anonymous_identity', 'password', 'phase2', 'ca_cert',
			'client_cert', 'priv_key', 'priv_key_pwd' ]);

	if (err)
		return err;
	if (clients[s.ifname])
		return 'two client sections for one interface';
	if (!eap)
		return `unknown method ${s.eap}`;
	if (!length(s.identity))
		return 'no user name';
	if (eap.password && !length(s.password))
		return 'no password';
	if (eap.cert && (!length(s.client_cert) || !length(s.priv_key)))
		return 'the TLS method needs a certificate and a private key';
	for (let name in [ 'ca_cert', 'client_cert', 'priv_key' ])
		if (length(s[name]) && !fs.access(s[name], 'r'))
			return `cannot read ${s[name]}`;
}

function client(s) {
	const method = uc(s.eap ?? 'PEAP');
	const eap = EAP[method];
	const error = client_error(s);
	const name = s.ifname ?? s['.name'];

	if (error) {
		syslog(LOG_ERR, '%s', `client ${name}: ${error}`);
		clients[name] ??= { error };
		return;
	}

	// Nothing is escaped between quotes, and a quote or a # inside confuses the search for comments.
	// The other form of a string is hex.
	const text = (value) => match(value, /["#]/) ? hexenc(value) : `"${value}"`;
	const lines = [
		`ctrl_interface=${RUN}/ctrl`,
		'ap_scan=0',
		'network={',
		'\tkey_mgmt=IEEE8021X',
		'\teapol_flags=0',
		`\teap=${method}`,
		`\tidentity=${text(s.identity)}`,
	];
	const add = (key, value) => length(value) ? push(lines, `\t${key}=${text(value)}`) : null;

	if (eap.password)
		add('password', s.password);
	if (eap.phase2) {
		const phase2 = length(s.phase2) ? s.phase2 : eap.phase2;
		add('phase2', index(phase2, '=') >= 0 ? phase2 : `auth=${uc(phase2)}`);
	}
	if (method != 'MD5') {
		add('anonymous_identity', s.anonymous_identity);
		add('ca_cert', s.ca_cert);
		add('client_cert', s.client_cert);
		add('private_key', s.priv_key);
		add('private_key_passwd', s.priv_key_pwd);
		if (!length(s.ca_cert))
			syslog(LOG_WARNING, '%s', `client ${name}: no CA certificate, the server is not checked`);
	}
	push(lines, '}');

	write_secret(`client-${name}.conf`, lines);
	clients[name] = { eap: method, checked: method != 'MD5' && length(s.ca_cert) > 0 };
}

// ---- Ports ----

const ports = {};

// With such an error the port cannot be protected at all, and it is left as it is.
function port_unusable(s) {
	const network = s.network ?? 'lan';
	const dev = net_device[network];
	let bridge = dev;

	let err = bad_ifname(s.ifname);
	if (err)
		return err;
	if (ports[s.ifname])
		return 'two port sections for one interface';
	if (clients[s.ifname])
		return 'this interface is also used as a client';
	if (used[s.ifname])
		return `the port belongs to the interface ${used[s.ifname]} itself, not to a bridge`;
	if (!dev)
		return `there is no network ${network}`;
	if (!bridges[bridge])
		bridge = replace(dev, /\.[0-9]+$/, '');
	if (!bridges[bridge])
		return `the network ${network} is not a bridge`;
	if (vlan_bridges[bridge])
		return `the bridge ${bridge} has VLAN filtering, this is not supported`;
	if (index(bridges[bridge], s.ifname) < 0)
		return `the port is not in the bridge ${bridge}`;
}

// With such an error nobody can log in, so the port stays closed.
function port_error(s) {
	let err = bad_text(s, [ 'auth_secret' ]);
	if (err)
		return err;
	if (!iptoarr(s.auth_server ?? ''))
		return 'no valid IP address of the RADIUS server';
	if (number(s.auth_port, 1812, 1, 65535) == null)
		return 'wrong port number of the RADIUS server';
	if (!length(s.auth_secret))
		return 'no secret of the RADIUS server';
	if (number(s.reauth_period, 3600, 0, 999999999) == null)
		return 'wrong time between two checks';
}

function port(s) {
	const name = s.ifname ?? s['.name'];
	const unusable = port_unusable(s);

	if (unusable) {
		syslog(LOG_ERR, '%s', `port ${name} is NOT protected: ${unusable}`);
		ports[name] ??= { error: unusable, unprotected: true };
		return;
	}

	const error = port_error(s);
	if (error) {
		syslog(LOG_ERR, '%s', `port ${name} stays closed: ${error}`);
		ports[name] = { error };
		return;
	}

	const hostname = replace(uci.get_first('system', 'system', 'hostname') ?? 'OpenWrt', /[[:cntrl:]]/g, '');
	const conf = write_secret(`port-${name}.conf`, [
		`interface=${name}`,
		'driver=wired',
		'logger_syslog=-1',
		'logger_syslog_level=2',
		'logger_stdout=0',
		'ieee8021x=1',
		'eapol_version=2',
		'use_pae_group_addr=1',
		`eap_reauth_period=${number(s.reauth_period, 3600, 0, 999999999)}`,
		'own_ip_addr=127.0.0.1',
		'dynamic_own_ip_addr=1',
		`nas_identifier=${hostname}`,
		`auth_server_addr=${s.auth_server}`,
		`auth_server_port=${number(s.auth_port, 1812, 1, 65535)}`,
		`auth_server_shared_secret=${s.auth_secret}`,
	]);
	ports[name] = { conf };
}

for (let old in fs.glob(`${RUN}/*.conf`))
	fs.unlink(old);

if (!release) {
	uci.load('wired8021x');
	uci.foreach('wired8021x', 'client', (s) => s.enabled == '1' ? client(s) : null);
	uci.foreach('wired8021x', 'port', (s) => s.enabled == '1' ? port(s) : null);
}

// ---- The marks in the network config ----

const wanted = filter(keys(ports), (name) => !ports[name].unprotected);
const marked = {};
const released = [];
let changed = false;
const sections = [];

uci.foreach('network', 'device', (s) => {
	push(sections, s);
});
for (let s in sections) {
	const id = s['.name'];
	if (s.name in wanted) {
		marked[s.name] = true;
		if (s.auth != '1') {
			uci.set('network', id, 'auth', '1');
			uci.set('network', id, 'dot1x', '1');
			changed = true;
		}
	} else if (s.dot1x == '1') {
		if (index(id, 'dot1x_') == 0) {
			uci.delete('network', id);
		} else {
			uci.delete('network', id, 'auth');
			uci.delete('network', id, 'dot1x');
		}
		push(released, s.name);
		changed = true;
	}
}
for (let name in wanted) {
	if (marked[name])
		continue;
	const id = 'dot1x_' + replace(name, /[^A-Za-z0-9_]/g, '_');
	uci.set('network', id, 'device');
	uci.set('network', id, 'name', name);
	uci.set('network', id, 'auth', '1');
	uci.set('network', id, 'dot1x', '1');
	changed = true;
}
if (changed) {
	if (!uci.commit('network'))
		die(`cannot save the network config: ${uci.error()}`);
	fs.writefile(`${RUN}/network-changed`, join('\n', filter(released, (name) => !bad_ifname(name))) + '\n');
}

fs.writefile(`${RUN}/plan.json.new`, sprintf('%J\n', { ports, clients }));
fs.rename(`${RUN}/plan.json.new`, `${RUN}/plan.json`);

// All names were checked above, they have no characters of the shell
const conf = filter(map(wanted, (name) => ports[name].conf), (path) => path);
fs.writefile(`${RUN}/plan.sh`,
	`PORTS="${join(' ', wanted)}"\n` +
	`CONFS="${join(' ', conf)}"\n` +
	`CLIENTS="${join(' ', filter(keys(clients), (name) => !clients[name].error))}"\n` +
	`ACTIVE="${length(ports) + length(clients) ? 1 : ''}"\n`);
