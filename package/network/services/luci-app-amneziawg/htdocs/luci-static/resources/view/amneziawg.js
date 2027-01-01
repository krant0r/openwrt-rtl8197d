'use strict';
'require view';
'require fs';
'require poll';
'require rpc';
'require uci';
'require ui';

const callInstances = rpc.declare({ object: 'luci.amneziawg', method: 'getAwgInstances' });
const callUnixtime = rpc.declare({ object: 'luci', method: 'getUnixtime', expect: { result: 0 } });
const callProtocols = rpc.declare({ object: 'network', method: 'get_proto_handlers', expect: { '': {} } });

/* Names of a .conf file and of the options in /etc/config/network */
const OPTIONS = {
	jc: 'awg_jc', jmin: 'awg_jmin', jmax: 'awg_jmax',
	s1: 'awg_s1', s2: 'awg_s2', s3: 'awg_s3', s4: 'awg_s4',
	h1: 'awg_h1', h2: 'awg_h2', h3: 'awg_h3', h4: 'awg_h4',
	i1: 'awg_i1', i2: 'awg_i2', i3: 'awg_i3', i4: 'awg_i4', i5: 'awg_i5',
	headerprotectionkey: 'awg_header_protection_key',
	contentpaddingaddition: 'awg_content_padding_addition',
	rekeyaftertime: 'awg_rekey_after_time', rekeytimeout: 'awg_rekey_timeout',
	rejectaftertime: 'awg_reject_after_time', keepalivetimeout: 'awg_keepalive_timeout',
	maxhandshakeattempts: 'awg_max_handshake_attempts',
	randomtrailers: 'awg_random_trailers', disablecookies: 'awg_disable_cookies'
};
const FLAGS = [ 'randomtrailers', 'disablecookies' ];
const KEY = /^[A-Za-z0-9+/]{43}=$/;
const NET4 = /^(\d{1,3}\.){3}\d{1,3}\/\d{1,2}$/;

function isNet4(net) {
	return NET4.test(net) && net.split(/[./]/).every((n, i) => +n <= (i < 4 ? 255 : 32));
}

/* A file of the Amnezia app: vpn://, then base64url of 4 bytes of length and zlib with JSON */
async function unpackVpn(text) {
	let data;

	try {
		const code = text.replace(/^vpn:\/\//, '').replace(/\s+/g, '').replace(/-/g, '+').replace(/_/g, '/');
		const bytes = Uint8Array.from(atob(code), (c) => c.charCodeAt(0)).slice(4);
		const stream = new Blob([ bytes ]).stream().pipeThrough(new DecompressionStream('deflate'));

		/* A plain Response is a class of LuCI here */
		data = JSON.parse(await new window.Response(stream).text());
	}
	catch (err) {
		throw new Error(_('The .vpn file is damaged.'));
	}

	const found = (data.containers || []).map((c) => c.awg?.last_config).find((c) => c);

	if (!found)
		throw new Error(_('There is no AmneziaWG connection in this file.'));

	const last = typeof found === 'string' ? JSON.parse(found) : found;

	return { text: last.config || '', mtu: last.mtu };
}

function parseConf(text) {
	const found = { interface: [], peer: [] };
	let part = null;

	for (const raw of text.split(/\r?\n/)) {
		const line = raw.trim();
		const head = line.match(/^\[(\w+)\]$/);

		if (!line || line[0] === '#' || line[0] === ';')
			continue;

		if (head) {
			part = {};
			(found[head[1].toLowerCase()] ??= []).push(part);
			continue;
		}

		const at = line.indexOf('=');

		if (part === null || at < 1)
			throw new Error(_('This is not a configuration of AmneziaWG.'));

		const name = line.slice(0, at).trim().toLowerCase();
		const value = line.slice(at + 1).trim();

		/* The start script of the protocol passes the values through printf %b */
		if (value.includes('\\'))
			throw new Error(_('Wrong value of %s.').format(name));

		part[name] = part[name] && name === 'address' ? part[name] + ',' + value : value;
	}

	if (found.interface.length !== 1 || found.peer.length !== 1)
		throw new Error(_('The configuration must have one [Interface] and one [Peer].'));

	const own = found.interface[0];
	const peer = found.peer[0];
	const end = (peer.endpoint || '').match(/^(?:\[([0-9a-fA-F:.]+)\]|([^\s:[\]]+)):(\d+)$/);

	if (!KEY.test(own.privatekey || ''))
		throw new Error(_('Wrong value of %s.').format('PrivateKey'));
	if (!KEY.test(peer.publickey || ''))
		throw new Error(_('Wrong value of %s.').format('PublicKey'));
	if (peer.presharedkey && !KEY.test(peer.presharedkey))
		throw new Error(_('Wrong value of %s.').format('PresharedKey'));
	if (!own.address)
		throw new Error(_('Wrong value of %s.').format('Address'));
	if (!end || +end[3] < 1 || +end[3] > 65535)
		throw new Error(_('Wrong value of %s.').format('Endpoint'));

	return { own, peer, host: end[1] || end[2], port: end[3] };
}

/* 10.8.1.19/32 -> 10.8.1.0/24: a client file does not name the network of the VPN */
function guessNetwork(addresses) {
	const own = addresses.find((a) => /^\d+\.\d+\.\d+\.\d+/.test(a));

	return own ? own.replace(/\.\d+(\/\d+)?$/, '.0/24') : '';
}

function words(node) {
	return node.value.split(/[\s,]+/).filter((w) => w);
}

return view.extend({
	handleReset: null,

	load() {
		return Promise.all([
			L.resolveDefault(callProtocols(), {}),
			uci.load('network'),
			uci.load('firewall')
		]);
	},

	field(title, node, help) {
		return E('div', { 'class': 'cbi-value' }, [
			E('label', { 'class': 'cbi-value-title' }, title),
			E('div', { 'class': 'cbi-value-field' }, [
				node,
				help ? E('div', { 'class': 'cbi-value-description' }, help) : ''
			])
		]);
	},

	checkbox(id, checked) {
		const node = E('input', { 'type': 'checkbox', 'id': id });

		node.checked = checked;

		return node;
	},

	peer() {
		return uci.sections('network', 'amneziawg_' + this.name)[0];
	},

	zone() {
		return uci.sections('firewall', 'zone').find((z) => L.toArray(z.network).includes(this.name));
	},

	/* A zone shared with other interfaces, for example wan, is not changed here */
	ownZone() {
		const zone = this.zone();

		return !zone || L.toArray(zone.network).length === 1;
	},

	describe() {
		const peer = this.peer();

		return peer
			? _('server %s, address of the router %s').format(
				(peer.endpoint_host || '?') + ':' + (peer.endpoint_port || '51820'),
				L.toArray(uci.get('network', this.name, 'addresses')).join(', '))
			: _('not set');
	},

	update() {
		if (!this.known)
			return Promise.resolve();

		return Promise.all([
			L.resolveDefault(callInstances(), {}),
			L.resolveDefault(callUnixtime(), 0)
		]).then(([ all, now ]) => {
			const peer = all?.[this.name]?.peers?.[0];
			const last = +(peer?.latest_handshake || 0);
			const ago = Math.max(0, now - last);

			/* A handshake is repeated at least every three minutes while the tunnel is alive */
			this.state.textContent = !peer ? _('Off')
				: !last ? _('No answer from the server')
				: ago > 200 ? _('No connection, the last answer was %d min ago').format(ago / 60)
				: _('Connected');
			this.traffic.textContent = last
				? _('received %1024mB, sent %1024mB').format(+peer.transfer_rx, +peer.transfer_tx) : '';
		});
	},

	readFile(ev) {
		const file = ev.target.files[0];

		if (file)
			file.text().then((text) => { this.config.value = text.trim(); });
	},

	render([ protocols ]) {
		const current = uci.sections('network', 'interface').find((s) => s.proto === 'amneziawg');

		this.known = 'amneziawg' in protocols;
		this.name = current ? current['.name'] : 'awg';

		const peer = this.peer();
		const nets = L.toArray(peer?.allowed_ips);
		const from = L.toArray(uci.get('firewall', 'awg_ssh', 'src_ip') || uci.get('firewall', 'awg_luci', 'src_ip'));

		this.state = E('strong', { 'id': 'awg-state' }, _('Off'));
		this.traffic = E('span');
		this.enabled = this.checkbox('awg-enabled', !!current && current.disabled !== '1');
		this.config = E('textarea', {
			'class': 'cbi-input-textarea', 'id': 'awg-config', 'style': 'width:100%;font-family:monospace',
			'rows': 5, 'spellcheck': 'false', 'autocomplete': 'off', 'placeholder': 'vpn://…   [Interface] …'
		});
		this.file = E('input', {
			'type': 'file', 'id': 'awg-file', 'accept': '.vpn,.conf,.txt', 'change': (ev) => this.readFile(ev)
		});
		this.now = E('span', { 'id': 'awg-now' }, this.describe());
		this.mode = E('select', { 'class': 'cbi-input-select', 'id': 'awg-mode', 'change': () => this.toggle() }, [
			E('option', { 'value': 'nets' }, _('only these networks')),
			E('option', { 'value': 'all' }, _('the whole Internet'))
		]);
		this.mode.value = nets.includes('0.0.0.0/0') && peer?.route_allowed_ips === '1' ? 'all' : 'nets';
		this.nets = E('input', { 'class': 'cbi-input-text', 'type': 'text', 'id': 'awg-nets', 'placeholder': '10.8.1.0/24' });
		this.nets.value = nets.filter((n) => n !== '0.0.0.0/0' && n !== '::/0').join(' ');
		this.netsRow = this.field(_('Networks'), this.nets,
			_('Separated by spaces. If empty, the network of the VPN is taken from the address of the router.'));
		this.home = this.checkbox('awg-home', !!uci.get('firewall', 'awg_lan'));
		this.ssh = this.checkbox('awg-ssh', !!uci.get('firewall', 'awg_ssh'));
		this.luci = this.checkbox('awg-luci', !!uci.get('firewall', 'awg_luci'));
		this.from = E('input', { 'class': 'cbi-input-text', 'type': 'text', 'id': 'awg-from', 'placeholder': '10.8.1.6' });
		this.from.value = from.join(' ');

		this.toggle();
		this.update();
		poll.add(() => this.update());

		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, 'AmneziaWG'),
			E('div', { 'class': 'cbi-map-descr' },
				_('A VPN that hides itself from the DPI of the provider. The router connects to a server as a client.')),
			this.known ? '' : E('div', { 'class': 'alert-message warning' }, [
				E('p', {}, _('The network service does not know AmneziaWG yet. Restart it once after the installation: the network of the router is gone for about a minute.')),
				E('button', {
					'class': 'btn cbi-button-action',
					'click': ui.createHandlerFn(this, () => fs.exec('/usr/libexec/amneziawg-page', [ 'restart-network' ])
						.then(() => ui.addNotification(null,
							E('p', {}, _('Restarting the network. Open this page again in a minute.')), 'info')))
				}, _('Restart the network'))
			]),
			E('div', { 'class': 'cbi-section' }, [
				this.field(_('State'), E('div', {}, [ this.state, ' ', this.traffic ])),
				this.field(_('Enable'), this.enabled),
				this.field(_('Connection'), this.now)
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, _('New key')),
				E('div', { 'class': 'cbi-section-descr' },
					_('A .vpn file of the Amnezia app or a .conf file. It replaces the server and all keys, the settings below stay. Leave it empty to keep the present key.')),
				this.field(_('File'), this.file),
				this.field(_('Or the text'), this.config)
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, _('What goes through the tunnel')),
				this.field(_('Traffic'), this.mode, _('With the whole Internet nothing opens while the server does not answer.')),
				this.netsRow,
				this.field(_('Devices of the home network'), this.home,
					_('Lets them use the tunnel. Without it only the router itself does.'))
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, _('Access to the router from the tunnel')),
				this.ownZone() ? '' : E('div', { 'class': 'alert-message warning' },
					_('The tunnel shares a firewall zone with other interfaces. Its access is set in Network → Firewall.')),
				this.field('SSH', this.ssh),
				this.field('LuCI', this.luci),
				this.field(_('Only from these addresses'), this.from,
					_('Addresses inside the VPN, separated by spaces. Empty: everybody in the VPN.'))
			])
		]);
	},

	toggle() {
		this.netsRow.style.display = this.mode.value === 'all' ? 'none' : '';

		for (const node of [ this.home, this.ssh, this.luci, this.from ])
			node.disabled = !this.ownZone();
	},

	writeKey({ own, peer, host, port }, mtu) {
		const name = this.name;
		const old = this.peer();
		/* A .conf file often has no MTU; 1376 is the value of the Amnezia app and fits PPPoE and L2TP */
		const size = own.mtu || mtu || 1376;

		if (!uci.get('network', name))
			uci.add('network', 'interface', name);

		uci.set('network', name, 'proto', 'amneziawg');
		uci.set('network', name, 'private_key', own.privatekey);
		uci.set('network', name, 'addresses', own.address.split(',').map((a) => a.trim()).filter((a) => a));
		uci.set('network', name, 'mtu', String(size));

		for (const key in OPTIONS) {
			const value = own[key];

			uci.set('network', name, OPTIONS[key], !value ? null
				: FLAGS.includes(key) ? (/^(on|1|true|yes)$/i.test(value) ? '1' : '0') : value);
		}

		for (const section of uci.sections('network', 'amneziawg_' + name))
			if (section['.name'] !== old?.['.name'])
				uci.remove('network', section['.name']);

		const id = old ? old['.name'] : uci.add('network', 'amneziawg_' + name, name + '_server');

		uci.set('network', id, 'description', host);
		uci.set('network', id, 'public_key', peer.publickey);
		uci.set('network', id, 'preshared_key', peer.presharedkey || null);
		uci.set('network', id, 'endpoint_host', host);
		uci.set('network', id, 'endpoint_port', port);
		uci.set('network', id, 'persistent_keepalive', peer.persistentkeepalive || '25');
	},

	section(type, name, wanted, values) {
		if (!wanted) {
			if (uci.get('firewall', name))
				uci.remove('firewall', name);
			return;
		}

		if (!uci.get('firewall', name))
			uci.add('firewall', type, name);

		for (const key in values)
			uci.set('firewall', name, key, values[key]);
	},

	writeFirewall(from) {
		let id = this.zone()?.['.name'];

		if (!id) {
			id = uci.add('firewall', 'zone', 'awg');

			for (const [ key, value ] of Object.entries({
				name: 'awg', network: [ this.name ], input: 'REJECT', output: 'ACCEPT', forward: 'REJECT', mtu_fix: '1'
			}))
				uci.set('firewall', id, key, value);
		}

		const src = uci.get('firewall', id, 'name');
		const allow = (title, ports) => ({
			name: title, src: src, src_ip: from.length ? from : null, proto: 'tcp', dest_port: ports, target: 'ACCEPT'
		});

		/* The server knows only the address of the router, so the home network hides behind it */
		uci.set('firewall', id, 'masq', this.home.checked ? '1' : null);
		this.section('forwarding', 'awg_lan', this.home.checked, { src: 'lan', dest: src });
		this.section('rule', 'awg_ping', true, {
			name: 'Ping over AmneziaWG', src: src, proto: 'icmp', icmp_type: 'echo-request', target: 'ACCEPT'
		});
		this.section('rule', 'awg_ssh', this.ssh.checked, allow('SSH over AmneziaWG', '22'));
		this.section('rule', 'awg_luci', this.luci.checked, allow('LuCI over AmneziaWG', '80 443'));
	},

	async handleSave() {
		try {
			const from = words(this.from);
			let text = this.config.value.trim();
			let mtu = null;

			if (from.some((a) => !isNet4(a.includes('/') ? a : a + '/32')))
				throw new Error(_('Wrong address in "%s".').format(_('Only from these addresses')));
			if (words(this.nets).some((n) => !isNet4(n)))
				throw new Error(_('Wrong address in "%s".').format(_('Networks')));

			if (/^vpn:\/\//.test(text))
				({ text, mtu } = await unpackVpn(text));

			if (text)
				this.writeKey(parseConf(text), mtu);

			const peer = this.peer();

			if (!peer)
				throw new Error(_('Add a key first.'));

			const nets = this.mode.value === 'all' ? [ '0.0.0.0/0' ] : words(this.nets);

			if (!nets.length)
				nets.push(guessNetwork(L.toArray(uci.get('network', this.name, 'addresses'))));
			if (!nets[0])
				throw new Error(_('Wrong address in "%s".').format(_('Networks')));

			uci.set('network', this.name, 'disabled', this.enabled.checked ? null : '1');
			uci.set('network', peer['.name'], 'allowed_ips', nets);
			uci.set('network', peer['.name'], 'route_allowed_ips', '1');

			if (this.ownZone())
				this.writeFirewall(from);

			await uci.save();
			await ui.changes.init();

			this.config.value = '';
			this.file.value = '';
			this.now.textContent = this.describe();

			if (this.mode.value !== 'all')
				this.nets.value = nets.join(' ');
		}
		catch (err) {
			/* Forget what was already changed in the memory of the page */
			uci.unload([ 'network', 'firewall' ]);
			await uci.load([ 'network', 'firewall' ]);
			ui.addNotification(null, E('p', {}, _('Not saved: %s').format(err.message)), 'error');

			throw err;
		}
	}
});
