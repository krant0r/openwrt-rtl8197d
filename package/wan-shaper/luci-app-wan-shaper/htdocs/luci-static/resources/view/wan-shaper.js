'use strict';
'require view';
'require form';
'require fs';
'require poll';
'require uci';

/* The init script gives its queue this handle */
const LIMIT = /^qdisc tbf 7197: dev (\S+) root (.*)$/m;

function readState() {
	return L.resolveDefault(fs.exec('/sbin/tc', [ 'qdisc', 'show' ]), {})
		.then((res) => res.stdout || '');
}

function describeState(text) {
	const found = String(text).match(LIMIT);

	if (!found)
		return _('There is no limit now.');

	const rate = (found[2].match(/\brate (\S+)/) || [])[1] || '?';

	if (/\boffloaded\b/.test(found[2]))
		return _('The switch limits %s to %s.').format(found[1], rate);

	return _('Only the traffic that passes the processor is limited on %s: this is not a port of the switch, or its driver is too old.').format(found[1]);
}

return view.extend({
	load() {
		return readState();
	},

	render(text) {
		const state = E('span', { 'id': 'wan-shaper-state' }, describeState(text));

		const m = new form.Map('wan-shaper', _('Upload limit'), [
			E('p', {}, _('When an upload takes the whole line, the queue in the modem or at the provider grows and the ping grows with it. A limit a bit below the speed of the line keeps this queue empty.')),
			E('p', {}, _('Measure the upload speed without the limit and enter 90–95 % of it. Then the ping stays low during uploads.')),
			E('p', {}, _('Unlike SQM, the limit works together with hardware NAT and takes no processor time. It limits only the upload, and does not share the speed fairly between devices. Do not use it together with SQM on the same interface.'))
		]);

		const s = m.section(form.NamedSection, 'main', 'wan-shaper');
		s.addremove = false;
		s.anonymous = true;

		let o = s.option(form.DummyValue, '_state', _('State'));
		o.renderWidget = () => state;

		o = s.option(form.Flag, 'enabled', _('Enable'));
		o.rmempty = false;

		o = s.option(form.Value, 'upload', _('Upload limit, kbit/s'),
			_('For 50 Mbit/s of the provider: 46000. The switch counts in steps of 64 kbit/s.'));
		o.datatype = 'range(64,100000)';
		o.placeholder = '46000';
		o.depends('enabled', '1');
		o.retain = true;
		o.rmempty = false;
		o.load = (section_id) => {
			const value = uci.get('wan-shaper', section_id, 'upload');

			return value === '0' ? null : value;
		};

		o = s.option(form.Value, 'ifname', _('Port'),
			_('The Internet port of the router is wan.'));
		for (const port of [ 'wan', 'lan1', 'lan2', 'lan3', 'lan4' ])
			o.value(port);
		o.datatype = 'netdevname';
		o.default = 'wan';
		o.depends('enabled', '1');
		o.retain = true;
		o.rmempty = false;

		poll.add(() => readState().then((text) => {
			state.textContent = describeState(text);
		}));

		return m.render();
	}
});
