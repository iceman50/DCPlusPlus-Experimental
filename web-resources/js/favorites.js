// Copyright (C) 2026 iceman50
// The favorite hubs.

import { api } from './api.js';
import { h, replace, field, attempt, toast, throttle } from './dom.js';

const EVENTS = ['favorite_hub_created', 'favorite_hub_updated', 'favorite_hub_removed'];

const FIELDS = [
	['name', 'Name'],
	['hub_url', 'Address'],
	['hub_description', 'Description'],
	['nick', 'Nick (empty: the usual one)'],
	['user_description', 'Your description (empty: the usual one)']
];

// The form that adds a favorite hub, or changes the one given.
function editor(hub, done) {
	const inputs = new Map(FIELDS.map(([key]) => [key, h('input', { type: 'text', autocapitalize: 'off', autocomplete: 'off',
		spellcheck: 'false', value: hub?.[key] || '', required: key === 'hub_url' })]));
	const password = h('input', { type: 'password', autocomplete: 'new-password',
		placeholder: hub?.has_password ? 'Unchanged' : '' });

	return h('form', { class: 'form card', onsubmit: attempt(async e => {
		e.preventDefault();
		const body = {};
		for(const [key, input] of inputs) {
			body[key] = input.value.trim();
		}
		// Left empty, the saved password stays.
		if(password.value) {
			body.password = password.value;
		}

		if(hub) {
			await api.patch(`favorite_hubs/${hub.id}`, body);
		} else {
			await api.post('favorite_hubs', body);
		}
		done();
	}) },
		h('h3', {}, hub ? 'Change the favorite hub' : 'Add a favorite hub'),
		FIELDS.map(([key, text]) => field(text, inputs.get(key))),
		field('Password', password),
		h('div', { class: 'actions' },
			h('button', { class: 'primary' }, 'Save'),
			h('button', { type: 'button', onclick: done }, 'Cancel')));
}

export function favoritesView(container) {
	const edit = api.can('favorite_hubs_edit');
	const items = h('div', { class: 'items' });
	const form = h('div', {});
	let closed = false;

	const close = () => replace(form);
	const open = hub => {
		replace(form, editor(hub, close));
		form.scrollIntoView({ block: 'nearest' });
	};

	const connect = hub => attempt(async () => {
		const opened = await api.get('hubs');
		const existing = opened.find(o => o.hub_url === hub.hub_url);
		const target = existing || await api.post('hubs', { hub_url: hub.hub_url });
		location.hash = `#/hubs/${target.id}`;
	});

	const row = hub => h('div', { class: 'bundle' },
		h('div', { class: 'info' },
			h('div', { class: 'name' }, hub.name || hub.hub_url),
			h('div', { class: 'detail' }, [hub.hub_description, hub.nick ? `Nick: ${hub.nick}` : null].filter(Boolean).join(' · ')),
			h('div', { class: 'detail path' }, hub.hub_url)),
		h('div', { class: 'actions' },
			api.can('hubs_edit') ? h('button', { type: 'button', onclick: connect(hub) }, 'Connect') : null,
			edit ? h('button', { type: 'button', onclick: () => open(hub) }, 'Change') : null,
			edit ? h('button', { type: 'button', onclick: attempt(async () => {
				if(confirm(`Remove “${hub.name || hub.hub_url}” from the favorite hubs?`)) {
					await api.remove(`favorite_hubs/${hub.id}`);
					toast('Removed');
				}
			}) }, 'Remove') : null));

	const refresh = throttle(() => {
		api.get('favorite_hubs/0/1000').then(hubs => {
			if(!closed) {
				replace(items, hubs.map(row), hubs.length ? null : h('p', { class: 'empty' }, 'There are no favorite hubs.'));
			}
		}).catch(() => {});
	}, 500);

	const off = EVENTS.map(name => api.on(name, () => refresh()));
	api.listen('favorite_hubs', EVENTS).catch(() => {});
	refresh();

	container.append(h('div', { class: 'page' },
		h('div', { class: 'row toolbar' },
			h('h2', {}, 'Favorite hubs'),
			edit ? h('button', { type: 'button', class: 'primary', onclick: () => open(null) }, 'Add') : null),
		form,
		items));

	return () => {
		closed = true;
		refresh.cancel();
		off.forEach(f => f());
		api.unlisten('favorite_hubs', EVENTS);
	};
}
