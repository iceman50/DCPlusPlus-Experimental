// Copyright (C) 2026 iceman50
// The client's most used settings. The server describes each one (its name, kind and limits).

import { api } from './api.js';
import { h, replace, field, attempt, toast } from './dom.js';

const GROUPS = [
	['Profile', ['nick', 'description', 'email', 'upload_speed', 'away_message', 'away_idle_time', 'away_no_bots']],
	['Downloads', ['download_directory', 'download_slots', 'download_max_start_speed', 'download_limit_main', 'segmented_downloads',
		'dont_download_shared', 'dont_download_queued', 'alt_search_auto']],
	['Uploads', ['upload_slots', 'upload_limit_main', 'upload_auto_grant_speed', 'upload_minislot_size']],
	['Share', ['share_hidden', 'share_no_zero_byte', 'share_follow_symlinks', 'share_max_size', 'refresh_time']],
	['Connection', ['connection_auto_v4', 'connection_mode_v4', 'connection_ip_v4', 'connection_ip_override_v4',
		'connection_mode_v6', 'connection_ip_v6', 'tcp_port', 'udp_port', 'tls_port']],
	['Chat and logs', ['show_joins', 'fav_show_joins', 'log_main', 'log_pm', 'log_downloads', 'log_uploads']]
];

// While the connection is detected automatically, these show what was found and can't be changed.
const AUTOMATIC = 'connection_auto_v4';
const DETECTED = ['connection_mode_v4', 'connection_ip_v4', 'connection_ip_override_v4', 'connection_mode_v6', 'connection_ip_v6',
	'tcp_port', 'udp_port', 'tls_port'];

function control(definition, value) {
	if(definition.options) {
		const select = h('select', {}, definition.options.map((o, i) => h('option', { value: String(i) }, o.name)));
		select.value = String(Math.max(0, definition.options.findIndex(o => o.id === value)));
		return { element: select, read: () => definition.options[Number(select.value)].id };
	}

	if(definition.type === 'boolean') {
		const box = h('input', { type: 'checkbox', checked: !!value });
		return { element: box, read: () => box.checked };
	}

	if(definition.type === 'text') {
		const area = h('textarea', { rows: 2, value: value ?? '' });
		return { element: area, read: () => area.value };
	}

	const number = definition.type === 'number';
	const input = h('input', {
		type: number ? 'number' : definition.type === 'password' ? 'password' : 'text',
		value: value ?? '',
		min: definition.min,
		max: definition.max,
		// A value that is empty already must not keep the other settings from being saved.
		required: !definition.optional && value !== '',
		autocapitalize: 'off',
		spellcheck: 'false'
	});
	return { element: input, read: () => number ? Number(input.value) : input.value };
}

export function settingsView(container) {
	const edit = api.can('settings_edit');
	const body = h('div', {}, h('p', { class: 'empty' }, 'Loading…'));
	let closed = false;

	const build = async () => {
		const keys = GROUPS.flatMap(([, list]) => list);
		const [definitions, values] = await Promise.all([
			api.post('settings/definitions', { keys }),
			api.post('settings/get', { keys })
		]);
		if(closed) {
			return;
		}

		const byKey = new Map(definitions.map(d => [d.key, d]));
		const controls = new Map(keys.map(key => [key, control(byKey.get(key), values[key])]));

		const apply = () => {
			const automatic = controls.get(AUTOMATIC).read();
			for(const key of DETECTED) {
				controls.get(key).element.disabled = automatic || !edit;
			}
		};
		for(const c of controls.values()) {
			c.element.disabled = !edit;
		}
		controls.get(AUTOMATIC).element.addEventListener('change', apply);
		apply();

		replace(body, h('form', { class: 'form', onsubmit: attempt(async e => {
			e.preventDefault();
			// Only what was changed is sent; the rest stays as it is.
			const changes = {};
			for(const [key, c] of controls) {
				if(!c.element.disabled && c.read() !== values[key]) {
					changes[key] = c.read();
				}
			}
			if(!Object.keys(changes).length) {
				toast('Nothing was changed.');
				return;
			}

			try {
				await api.post('settings/set', changes);
			} catch(error) {
				const title = byKey.get(error.field)?.title;
				throw title ? new Error(`${title}: ${error.message}`) : error;
			}
			toast('Saved');
			await build();
		}) },
			GROUPS.map(([title, list]) => h('fieldset', {},
				h('legend', {}, title),
				list.map(key => {
					const definition = byKey.get(key);
					const element = controls.get(key).element;
					return definition.type === 'boolean' ?
						h('label', { class: 'check' }, element, definition.title) :
						field(definition.title, element);
				}))),
			edit ? h('button', { class: 'primary' }, 'Save changes') : null));
	};

	attempt(build)();
	container.append(h('div', { class: 'page' },
		h('div', { class: 'row toolbar' }, h('h2', {}, 'Settings')),
		h('p', { class: 'status-line' }, 'These are the most used settings; the rest are in the client\'s own Settings dialog.'),
		body));

	return () => {
		closed = true;
	};
}
