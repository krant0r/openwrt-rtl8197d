'use strict';
'require view';
'require fs';
'require poll';
'require ui';

const DIR = '/opt/zapret2/';
const HOSTS = DIR + 'ipset/zapret-hosts-user.txt';
const EXCLUDE = DIR + 'ipset/zapret-hosts-user-exclude.txt';
const PAGE = '/usr/libexec/zapret2-page';

/* The config is a shell file of the author with a lot of comments. Only the values are replaced. */
function pattern(key) {
	return new RegExp('^' + key + '=(?:"([^"]*)"|([^\\n]*))$', 'm');
}

function getValue(text, key) {
	const found = text.match(pattern(key));

	return found ? (found[1] ?? found[2] ?? '') : '';
}

function setValue(text, key, value) {
	const line = key + '="' + value + '"';

	return pattern(key).test(text)
		? text.replace(pattern(key), () => line)
		: text.replace(/\n*$/, '\n' + line + '\n');
}

function run(...args) {
	return fs.exec(PAGE, args).then((res) => {
		if (res.code)
			throw new Error((res.stdout || res.stderr || _('Unknown error')).trim());

		return res.stdout || '';
	});
}

function parseStatus(text) {
	const parts = String(text || '').split(/^---$/m);
	const words = parts[0].split(/\s+/);

	return {
		running: words.includes('running'),
		busy: words.includes('busy'),
		finding: words.includes('finding'),
		results: (parts[1] || '').trim().split('\n').filter((line) => line),
		log: (parts[2] || '').trim()
	};
}

/*
 * One profile per port, they are separated by --new. No --filter-l7=tls: some strategies change
 * the TCP handshake, where nobody knows about TLS yet, and the search does not use it either.
 */
function useStrategy(options, strategy) {
	const profile = '--filter-tcp=443 <HOSTLIST> ' + strategy;
	const profiles = options.split(/\s--new(?=\s|$)/).map((p) => p.trim()).filter((p) => p);
	const index = profiles.findIndex((p) => /--filter-tcp=443(\s|$)/.test(p));

	if (index < 0)
		profiles.push(profile);
	else
		profiles[index] = profile;

	return '\n' + profiles.join(' --new\n') + '\n';
}

return view.extend({
	handleSaveApply: null,
	handleReset: null,

	load() {
		return Promise.all([
			fs.read(DIR + 'config'),
			L.resolveDefault(fs.read(HOSTS), ''),
			L.resolveDefault(fs.read(EXCLUDE), ''),
			L.resolveDefault(run('status'), '')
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

	area(value, rows) {
		return E('textarea', {
			'class': 'cbi-input-textarea',
			'style': 'width:100%;font-family:monospace',
			'rows': rows,
			'spellcheck': 'false',
			'wrap': 'soft'
		}, value);
	},

	update(status) {
		this.state.textContent = status.finding ? _('The search for a strategy is running, zapret2 is stopped until it ends')
			: status.busy ? _('Restarting…')
			: status.running ? _('Running') : _('Stopped');

		this.findButton.disabled = status.finding || status.busy;
		this.stopButton.disabled = !status.finding;
		this.log.textContent = status.log;
		this.log.style.display = status.log ? '' : 'none';

		const shown = status.results.join('\n');

		if (shown === this.shown)
			return;

		this.shown = shown;

		const rows = status.results.map((line) => {
			const found = line.match(/ : nfqws2 (.+)$/);

			return E('p', {}, [
				E('code', { 'style': 'overflow-wrap:anywhere' }, line.replace(/^\S+ ipv4 /, '')), ' ',
				found ? E('button', {
					'class': 'btn cbi-button-action',
					'click': (ev) => {
						ev.preventDefault();
						this.options.value = useStrategy(this.options.value, found[1]).trim();
						this.options.scrollIntoView({ block: 'center' });
					}
				}, _('Use')) : ''
			]);
		});

		this.results.replaceChildren(...rows);
	},

	render([ config, hosts, exclude, status ]) {
		this.state = E('strong');
		this.log = E('pre', { 'style': 'white-space:pre-wrap;overflow-wrap:anywhere' });
		this.results = E('div');

		this.enabled = E('input', { 'type': 'checkbox', 'id': 'zapret2-enabled' });
		this.enabled.checked = getValue(config, 'NFQWS2_ENABLE') === '1';

		this.mode = E('select', { 'class': 'cbi-input-select', 'id': 'zapret2-mode' }, [
			E('option', { 'value': 'none' }, _('all sites')),
			E('option', { 'value': 'hostlist' }, _('only the sites of the list')),
			E('option', { 'value': 'autohostlist' }, _('the list, and add blocked sites automatically')),
			E('option', { 'value': 'ipset' }, _('only the IP addresses of zapret-ip.txt'))
		]);
		this.mode.value = getValue(config, 'MODE_FILTER') || 'none';

		this.options = this.area(getValue(config, 'NFQWS2_OPT').trim(), 10);
		this.hosts = this.area(hosts, 8);
		this.exclude = this.area(exclude, 5);

		this.domain = E('input', {
			'class': 'cbi-input-text', 'type': 'text', 'placeholder': 'example.com', 'id': 'zapret2-domain'
		});
		this.findButton = E('button', {
			'class': 'btn cbi-button-action',
			'click': ui.createHandlerFn(this, () => run('find', this.domain.value.trim())
				.then(() => this.refresh())
				.catch((err) => ui.addNotification(null, E('p', {}, err.message), 'error')))
		}, _('Find a strategy'));
		this.stopButton = E('button', {
			'class': 'btn cbi-button-negative',
			'click': ui.createHandlerFn(this, () => run('stop-find').then(() => this.refresh()))
		}, _('Stop'));

		this.update(parseStatus(status));
		poll.add(() => this.refresh());

		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, 'zapret2'),
			E('div', { 'class': 'cbi-map-descr' }, [
				_('Changes the first packets of a connection so that the DPI of the provider does not recognize it. Hardware NAT stays on, the rest of the connection does not take processor time.'), ' ',
				E('a', { 'href': 'https://github.com/bol-van/zapret2/blob/master/docs/manual.md', 'target': '_blank', 'rel': 'noreferrer' }, _('Manual of the author'))
			]),
			E('div', { 'class': 'cbi-section' }, [
				this.field(_('State'), this.state),
				this.field(_('Enable'), this.enabled),
				this.field(_('Apply to'), this.mode, _('An empty list means all sites.')),
				this.field(_('Sites'), this.hosts, _('One name per line, subdomains are included.')),
				this.field(_('Exceptions'), this.exclude, _('These sites are never changed. Not used for "all sites".')),
				this.field(_('Strategy'), this.options, _('Options of nfqws2. They depend on the provider, use the search below.'))
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, _('Search for a strategy')),
				E('div', { 'class': 'cbi-section-descr' }, _('Tries many strategies for one blocked site (blockcheck2, HTTPS with TLS 1.2). It takes from some minutes to an hour. Working strategies show up at once, you can stop at the first one. Press "Use" next to it, then save.')),
				this.field(_('Blocked site'), E('div', {}, [ this.domain, ' ', this.findButton, ' ', this.stopButton ])),
				this.results,
				this.log
			])
		]);
	},

	refresh() {
		return L.resolveDefault(run('status'), null).then((text) => {
			if (text !== null)
				this.update(parseStatus(text));
		});
	},

	handleSave() {
		const options = this.options.value.replace(/\r/g, '').trim();

		/* The value is inside double quotes of a shell file */
		if (/["`$\\]/.test(options)) {
			ui.addNotification(null, E('p', {}, _('The strategy must not contain any of these characters: %s').format('" ` $ \\')), 'error');
			return Promise.resolve();
		}

		const list = (area) => {
			const text = area.value.replace(/\r/g, '').trim();

			return text ? text + '\n' : '';
		};

		/* Read again: the file may have been edited over SSH */
		return fs.read(DIR + 'config').then((text) => {
			text = setValue(text, 'NFQWS2_ENABLE', this.enabled.checked ? '1' : '0');
			text = setValue(text, 'MODE_FILTER', this.mode.value);
			text = setValue(text, 'NFQWS2_OPT', '\n' + options + '\n');

			return fs.write(DIR + 'config.new', text);
		}).then(() => fs.write(HOSTS, list(this.hosts)))
			.then(() => fs.write(EXCLUDE, list(this.exclude)))
			.then(() => run('apply'))
			.then(() => {
				ui.addNotification(null, E('p', {}, _('Saved, zapret2 is restarting.')), 'info');

				return this.refresh();
			})
			.catch((err) => ui.addNotification(null, E('p', {}, _('Not saved: %s').format(err.message)), 'error'));
	}
});
