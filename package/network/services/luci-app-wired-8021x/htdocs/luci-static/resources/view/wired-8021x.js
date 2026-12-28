'use strict';
'require view';
'require form';
'require poll';
'require rpc';
'require uci';
'require dom';
'require tools.widgets as widgets';

const callStatus = rpc.declare({
	object: 'wired8021x',
	method: 'status',
	expect: { '': {} }
});

/* The names of the methods as an administrator of the network gives them */
const EAP_METHODS = [
	[ 'PEAP', _('PEAP (user name and password)') ],
	[ 'TTLS', _('TTLS (user name and password)') ],
	[ 'TLS', _('TLS (certificate)') ],
	[ 'MD5', _('MD5 (old, no encryption)') ]
];

function portState(port) {
	if (!port.protected)
		return [ 'danger', _('Not protected') ];
	if (port.error)
		return [ 'danger', _('Error') ];
	if (port.open)
		return [ 'success', _('Open, the device is logged in') ];
	if (!port.link)
		return [ 'notice', _('Closed, no cable') ];
	if (!port.running)
		return [ 'warning', _('Closed, the service is starting') ];
	return [ 'warning', _('Closed, waiting for a login') ];
}

function clientState(client) {
	if (client.error)
		return [ 'danger', _('Error') ];
	if (!client.link)
		return [ 'notice', _('No cable') ];
	if (client.authorized)
		return [ 'success', _('Logged in') ];
	if (!client.running)
		return [ 'warning', _('The service is starting') ];
	return [ 'warning', _('Not logged in') ];
}

function renderStatus(status) {
	const rows = [];

	for (const [ name, client ] of Object.entries(status?.clients ?? {})) {
		const [ level, text ] = clientState(client);
		rows.push([ name, _('Router logs in'), E('span', { 'class': `label ${level}` }, text),
			client.error || (client.checked === false ? _('The server is not checked') : '-') ]);
	}
	for (const [ name, port ] of Object.entries(status?.ports ?? {})) {
		const [ level, text ] = portState(port);
		const devices = Object.keys(port.devices ?? {}).filter((mac) => port.devices[mac]);
		rows.push([ name, _('Protected port'), E('span', { 'class': `label ${level}` }, text),
			port.error || devices.join(', ') || '-' ]);
	}

	if (!rows.length)
		return E('p', {}, E('em', {}, _('Nothing is switched on, or the service does not run.')));

	return E('table', { 'class': 'table' }, [
		E('tr', { 'class': 'tr table-titles' },
			[ _('Port'), _('Role'), _('State'), _('Details') ].map((title) => E('th', { 'class': 'th' }, title)))
	].concat(rows.map((row) => E('tr', { 'class': 'tr' },
		row.map((cell) => E('td', { 'class': 'td' }, cell))))));
}

function bridgePorts() {
	const names = [];
	uci.sections('network', 'device', (s) => {
		if (s.type == 'bridge')
			names.push(...L.toArray(s.ports));
	});
	return [ ...new Set(names) ].sort();
}

function noControlCharacters(section_id, value) {
	return /[\x00-\x1f\x7f]/.test(value ?? '') ? _('Line breaks and tabs are not allowed') : true;
}

return view.extend({
	load() {
		return Promise.all([
			L.resolveDefault(callStatus(), {}),
			uci.load('network')
		]);
	},

	render([ status ]) {
		let s, o;

		const m = new form.Map('wired8021x', _('Wired 802.1X'),
			_('802.1X is a login for a network cable. The router can log in to the network of a provider or an office, and it can ask devices to log in before they get into your network.'));

		s = m.section(form.TypedSection, '_status');
		s.anonymous = true;
		s.render = () => E('div', { 'class': 'cbi-section' }, [
			E('h3', {}, _('State')),
			E('div', { 'id': 'wired-8021x-status' }, renderStatus(status))
		]);

		s = m.section(form.TypedSection, 'client', _('The router logs in'),
			_('For the port that goes to the provider or to the office, usually "wan". The address settings of this port stay in Network, Interfaces.'));
		s.addremove = true;
		s.anonymous = true;
		s.addbtntitle = _('Add a login');

		o = s.option(form.Flag, 'enabled', _('Switch on'));
		o.rmempty = false;

		o = s.option(widgets.DeviceSelect, 'ifname', _('Port'));
		o.rmempty = false;
		o.noaliases = true;
		o.nobridges = true;
		o.default = 'wan';

		o = s.option(form.ListValue, 'eap', _('Method'), _('The administrator of that network knows it. PEAP is the most common.'));
		for (const [ value, title ] of EAP_METHODS)
			o.value(value, title);
		o.default = 'PEAP';
		o.rmempty = false;

		o = s.option(form.Value, 'identity', _('User name'));
		o.validate = noControlCharacters;
		o.rmempty = false;

		o = s.option(form.Value, 'password', _('Password'));
		o.password = true;
		o.validate = noControlCharacters;
		o.depends('eap', 'PEAP');
		o.depends('eap', 'TTLS');
		o.depends('eap', 'MD5');
		o.rmempty = false;

		o = s.option(form.ListValue, 'phase2', _('Inner method'), _('How the password is sent inside the encrypted channel. Usually MSCHAPv2.'));
		o.value('MSCHAPV2', 'MSCHAPv2');
		o.value('PAP');
		o.value('CHAP');
		o.value('MSCHAP');
		o.value('GTC');
		o.default = 'MSCHAPV2';
		o.depends('eap', 'PEAP');
		o.depends('eap', 'TTLS');

		o = s.option(form.Value, 'anonymous_identity', _('Open name'), _('Optional. This name is sent without encryption instead of the user name.'));
		o.validate = noControlCharacters;
		o.optional = true;
		o.depends('eap', 'PEAP');
		o.depends('eap', 'TTLS');

		o = s.option(form.FileUpload, 'ca_cert', _('CA certificate'), _('With it the router checks that the server is real. Without it a false server on the cable can get the password.'));
		o.root_directory = '/etc/luci-uploads';
		o.optional = true;
		o.depends('eap', 'PEAP');
		o.depends('eap', 'TTLS');
		o.depends('eap', 'TLS');

		o = s.option(form.FileUpload, 'client_cert', _('Certificate of the router'));
		o.root_directory = '/etc/luci-uploads';
		o.rmempty = false;
		o.depends('eap', 'TLS');

		o = s.option(form.FileUpload, 'priv_key', _('Private key of the router'));
		o.root_directory = '/etc/luci-uploads';
		o.rmempty = false;
		o.depends('eap', 'TLS');

		o = s.option(form.Value, 'priv_key_pwd', _('Password of the private key'));
		o.password = true;
		o.validate = noControlCharacters;
		o.optional = true;
		o.depends('eap', 'TLS');

		s = m.section(form.TypedSection, 'port', _('Devices log in on a port'),
			_('The port is closed until a RADIUS server accepts the device on the cable. It closes again when the cable is pulled out, when the device logs off, and when a repeated check fails. After the first device has logged in, the port is open for everything behind it, for example behind a switch.'));
		s.addremove = true;
		s.anonymous = true;
		s.addbtntitle = _('Add a port');

		o = s.option(form.DummyValue, '_warning');
		o.rawhtml = true;
		o.cfgvalue = () => '<strong>%h</strong>'.format(
			_('Do not choose the port you manage the router through. You would lose access over the cable. Check first that you can open this page over Wi-Fi or another port.'));

		o = s.option(form.Flag, 'enabled', _('Switch on'));
		o.rmempty = false;

		o = s.option(form.ListValue, 'ifname', _('Port'), _('Only ports of a bridge can be protected.'));
		for (const name of bridgePorts())
			o.value(name);
		o.rmempty = false;
		o.validate = function(section_id, value) {
			if (!value)
				return _('Choose a port');
			for (const other of uci.sections('wired8021x', 'port'))
				if (other['.name'] != section_id && this.section.formvalue(other['.name'], 'ifname') == value)
					return _('This port is already in the list');
			return true;
		};

		o = s.option(widgets.NetworkSelect, 'network', _('Network'), _('The network the device gets into after the login.'));
		o.nocreate = true;
		o.default = 'lan';
		o.rmempty = false;

		o = s.option(form.Value, 'auth_server', _('RADIUS server'), _('IP address of the server that knows the users. It must be reachable without this port.'));
		o.datatype = 'ipaddr("nomask")';
		o.placeholder = '192.168.1.10';
		o.rmempty = false;

		o = s.option(form.Value, 'auth_port', _('Port number of the server'));
		o.datatype = 'port';
		o.placeholder = '1812';

		o = s.option(form.Value, 'auth_secret', _('Secret of the server'), _('The same secret is set on the RADIUS server for this router.'));
		o.password = true;
		o.validate = noControlCharacters;
		o.rmempty = false;

		o = s.option(form.Value, 'reauth_period', _('Repeat the check, seconds'), _('The device has to log in again after this time. 0 means never. If the server does not answer then, the port closes.'));
		o.datatype = 'range(0,999999999)';
		o.placeholder = '3600';

		poll.add(() => L.resolveDefault(callStatus(), {}).then((reply) => {
			const node = document.getElementById('wired-8021x-status');
			status = reply;
			if (node)
				dom.content(node, renderStatus(status));
		}), 5);

		return m.render();
	}
});
