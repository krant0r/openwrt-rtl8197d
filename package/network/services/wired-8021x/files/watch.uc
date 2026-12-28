// Opens and closes the protected ports: hostapd says who is authorized, netifd puts the port into
// the bridge or takes it out. Everything that is not known counts as "closed".
'use strict';

import * as fs from 'fs';
import * as uloop from 'uloop';
import * as libubus from 'ubus';
import * as socket from 'socket';
import { openlog, syslog, LOG_PID, LOG_DAEMON, LOG_ERR, LOG_NOTICE } from 'log';

const RUN = '/var/run/wired-8021x';

// Events come at once, this is only for those that were lost
const CHECK_MS = 2000;

// When to ask an unknown device for its name, in seconds after the link has come up, and then again
// and again after the last of them. Not more often: a wrong password could lock the account.
const ASK_AFTER = [ 1, 8 ];
const ASK_EVERY = 60;

function read_plan() {
	return json(fs.readfile(`${RUN}/plan.json`));
}

const plan = read_plan();
const ports = {};

openlog('wired-8021x', LOG_PID, LOG_DAEMON);
uloop.init();

// A hostapd that does not answer in 3 seconds is as good as dead
const ubus = libubus.connect(null, 3);
if (!ubus)
	die('no connection to ubus');

function sysfs(name, file) {
	const text = fs.readfile(`/sys/class/net/${name}/${file}`);
	return text == null ? null : +trim(text);
}

function in_bridge(name) {
	return fs.readlink(`/sys/class/net/${name}/master`) != null;
}

function set_auth(name, value) {
	ubus.call('network.device', 'set_state', { name, auth_status: value });
}

function set_error(p, error) {
	if (error && p.error != error)
		syslog(LOG_ERR, '%s', `port ${p.name}: ${error}`);
	p.error = error;
}

function close_port(p, why) {
	// The port has just been switched off in the config, and the init script gives it back
	let now = plan;
	try { now = read_plan(); } catch (e) {}
	if (!now.ports[p.name] || now.ports[p.name].unprotected)
		return;

	const was_open = in_bridge(p.name);

	set_auth(p.name, false);
	if (in_bridge(p.name)) {
		// The port was in the bridge before netifd knew that it needs a login. netifd acts only
		// on a change of the status.
		set_auth(p.name, true);
		set_auth(p.name, false);
	}
	if (in_bridge(p.name)) {
		system([ 'ip', 'link', 'set', 'dev', p.name, 'nomaster' ]);
		set_error(p, in_bridge(p.name)
			? 'cannot take the port out of the bridge, it is OPEN'
			: 'netifd did not take the port out of the bridge, it was forced');
	}
	p.open = false;
	if (was_open)
		syslog(LOG_NOTICE, '%s', `port ${p.name} closed: ${why}`);
}

// hostapd says nothing on a cable until the device has sent something. But some devices wait for a
// question, for example wpa_supplicant after a short loss of the link. A switch asks, so do we.
// hostapd takes over as soon as there is an answer.
function ask(p) {
	const eapol = chr(
		0x01, 0x80, 0xc2, 0x00, 0x00, 0x03,	// all 802.1X devices on this cable
		...map(split(trim(fs.readfile(`/sys/class/net/${p.name}/address`)), ':'), (byte) => hex(byte)),
		0x88, 0x8e,				// EAPOL
		2, 0, 0, 5,				// version 2, EAP packet, length
		1, 0, 0, 5, 1,				// EAP: request, number 0, length, identity
		...map(split(sprintf('%37s', ''), ''), () => 0));	// up to 60 bytes
	const sock = socket.create(socket.AF_PACKET, socket.SOCK_RAW, 0);

	if (sock?.send(eapol, 0, { family: socket.AF_PACKET, interface: p.name, address: '01:80:c2:00:00:03' }) == null)
		syslog(LOG_ERR, '%s', `port ${p.name}: cannot ask the device to log in: ${socket.error()}`);
	sock?.close();
}

function ask_later(p) {
	p.asked = 0;
	p.ask_at = clock(true)[0] + ASK_AFTER[0];
}

function ask_if_time(p) {
	const now = clock(true)[0];

	if (now < p.ask_at)
		return;
	const next = ASK_AFTER[++p.asked];
	p.ask_at = now + (next ? next - ASK_AFTER[p.asked - 1] : ASK_EVERY);
	ask(p);
}

function forget_devices(p) {
	if (p.conf)
		ubus.call(`hostapd.${p.name}`, 'del_clients');
}

function authorized(p) {
	const reply = p.conf ? ubus.call(`hostapd.${p.name}`, 'get_clients') : null;

	p.hostapd = reply != null;
	p.devices = {};
	for (let mac, info in reply?.clients)
		p.devices[mac] = !!info.authorized;
	return filter(keys(p.devices), (mac) => p.devices[mac]);
}

function check(p) {
	// Another device may be on the cable now. The counter also shows a loss that is already over.
	const losses = sysfs(p.name, 'carrier_down_count');
	if (losses !== p.losses) {
		p.losses = losses;
		close_port(p, 'the link was lost');
		forget_devices(p);
		ask_later(p);
	}

	const devices = authorized(p);
	const link = sysfs(p.name, 'carrier') == 1;
	const bridged = in_bridge(p.name);

	if (!link)
		ask_later(p);
	else if (p.hostapd && !length(p.devices))
		ask_if_time(p);

	if (link && length(devices)) {
		if (!bridged) {
			set_auth(p.name, false);
			set_auth(p.name, true);
			if (in_bridge(p.name)) {
				set_error(p, null);
				syslog(LOG_NOTICE, '%s', `port ${p.name} opened for ${join(', ', devices)}`);
			} else {
				set_error(p, 'netifd did not put the port into the bridge');
			}
		}
		p.open = in_bridge(p.name);
	} else if (bridged || p.open) {
		close_port(p, !link ? 'no link' : p.hostapd ? 'the device is not authorized' : 'hostapd does not run');
	}
}

function attach(p) {
	if (!p.conf || p.events)
		return;

	const events = ubus.subscriber(
		() => uloop.timer(0, () => check(p)),
		() => {
			p.events = null;
			check(p);
		});
	if (!events.subscribe(`hostapd.${p.name}`))
		return;
	p.events = events;

	// A new hostapd does not know the devices, and an authorized device sends nothing by itself.
	// A short loss of the link makes it start again. This is also right when hostapd has worked
	// all the time and only this program is new: nobody has watched the cable.
	close_port(p, 'a new start');
	forget_devices(p);
	system([ 'ip', 'link', 'set', 'dev', p.name, 'down' ]);
	system([ 'ip', 'link', 'set', 'dev', p.name, 'up' ]);
	p.losses = sysfs(p.name, 'carrier_down_count');
	ask_later(p);
}

let netifd;
function attach_netifd() {
	if (netifd)
		return;
	const events = ubus.subscriber(
		(req) => {
			const p = ports[req.data?.name];
			if (p && req.type == 'link_down')
				uloop.timer(0, () => check(p));
		},
		() => { netifd = null; });
	if (events.subscribe('network.device'))
		netifd = events;
}

// The same as wpa_cli, over the control socket of wpa_supplicant
function tell_supplicant(name, command) {
	const own = `${RUN}/watch-${name}.sock`;
	const sock = socket.create(socket.AF_UNIX, socket.SOCK_DGRAM, 0);
	let reply;

	fs.unlink(own);
	if (sock?.bind({ family: socket.AF_UNIX, path: own }) &&
	    sock.connect({ family: socket.AF_UNIX, path: `${RUN}/ctrl/${name}` }) &&
	    sock.send(command) &&
	    socket.poll(1000, [ sock, socket.POLLIN ]))
		reply = sock.recv(4096, socket.MSG_DONTWAIT);
	sock?.close();
	fs.unlink(own);
	return reply;
}

function client_status(name) {
	const reply = tell_supplicant(name, 'STATUS');
	const status = {};

	for (let line in split(reply ?? '', '\n')) {
		const pair = split(line, '=', 2);
		if (length(pair) == 2)
			status[pair[0]] = pair[1];
	}
	return {
		...plan.clients[name],
		running: reply != null,
		link: sysfs(name, 'carrier') == 1,
		authorized: status['suppPortStatus'] == 'Authorized' && status['EAP state'] == 'SUCCESS',
		eap_state: status['EAP state'],
	};
}

// wpa_supplicant does not look at the cable. After a loss of the link it would only wait until the
// other side asks for a login, and not every switch does.
const client_losses = {};
function check_client(name) {
	const losses = sysfs(name, 'carrier_down_count');

	client_losses[name] ??= losses;
	if (losses !== client_losses[name] && sysfs(name, 'carrier') == 1 &&
	    tell_supplicant(name, 'REASSOCIATE'))
		client_losses[name] = losses;
}

for (let name, conf in plan.ports) {
	if (conf.unprotected)
		continue;
	const p = ports[name] = { name, conf: conf.conf, losses: sysfs(name, 'carrier_down_count'), devices: {} };
	ask_later(p);
	close_port(p, 'a new start');
}

const object = ubus.publish('wired8021x', {
	status: {
		// uhttpd adds the session of LuCI, and ubus refuses arguments that are not listed
		args: { ubus_rpc_session: '' },
		call: () => {
			const reply = { ports: {}, clients: {} };
			for (let name, conf in plan.ports) {
				const p = ports[name];
				reply.ports[name] = {
					open: in_bridge(name),
					link: sysfs(name, 'carrier') == 1,
					protected: !!p,
					running: !!p?.hostapd,
					devices: p?.devices ?? {},
					error: conf.error ?? p?.error,
				};
			}
			for (let name in plan.clients)
				reply.clients[name] = client_status(name);
			return reply;
		},
	},
});

const started = ubus.listener('ubus.object.add', (event, data) => {
	const name = match(data?.path ?? '', /^hostapd\.(.+)$/)?.[1];
	if (ports[name])
		uloop.timer(0, () => attach(ports[name]));
});

let failures = 0;
function check_all() {
	// The connection does not come back by itself after a restart of ubusd. procd starts us again.
	failures = length(ubus.list('network.device')) ? 0 : failures + 1;
	if (failures > 3) {
		syslog(LOG_ERR, 'no answer from netifd, starting again');
		uloop.end();
		return;
	}

	attach_netifd();
	for (let name, p in ports) {
		attach(p);
		check(p);
	}
	for (let name, client in plan.clients)
		if (!client.error)
			check_client(name);
}

check_all();
const checks = uloop.interval(CHECK_MS, check_all);

uloop.run();

for (let name, p in ports)
	close_port(p, '802.1X was stopped');
