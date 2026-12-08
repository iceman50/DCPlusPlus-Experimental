// Copyright (C) 2026 iceman50
// The open hubs, their chat and users, and connecting to more.

import { api } from './api.js';
import { h, replace, formatBytes, attempt, throttle } from './dom.js';
import { store, watch, unreadOf } from './store.js';
import { chatView } from './chat.js';
import { openPrivateChat } from './messages.js';
import { openFileList } from './files.js';

const MAX_USERS = 5000;
const MAX_USERS_SHOWN = 500;
const USER_EVENTS = ['hub_user_connected', 'hub_user_updated', 'hub_user_disconnected'];

const hubName = hub => hub.identity?.name || hub.hub_url;

function hubList(selected) {
	const items = h('div', { class: 'items' });
	const render = () => replace(items,
		[...store.hubs.values()].map(hub => h('a', { class: `item${hub.id === selected ? ' selected' : ''}`, href: `#/hubs/${hub.id}` },
			h('span', { class: `dot ${hub.connect_state?.id || ''}`, title: hub.connect_state?.str }),
			h('span', { class: 'name' }, hubName(hub)),
			unreadOf(hub) && hub.id !== selected ? h('span', { class: 'badge' }, unreadOf(hub)) : null)),
		store.hubs.size ? null : h('p', { class: 'empty' }, 'No hubs are open.'));
	render();

	return {
		element: h('aside', { class: 'list' },
			items,
			api.can('hubs_edit') ? h('a', { class: 'button primary add', href: '#/hubs/new' }, 'Connect to a hub') : null),
		render
	};
}

function connectPane() {
	const connect = async url => {
		const existing = [...store.hubs.values()].find(hub => hub.hub_url === url);
		const hub = existing || await api.post('hubs', { hub_url: url });
		location.hash = `#/hubs/${hub.id}`;
	};

	const address = h('input', { type: 'text', inputmode: 'url', autocapitalize: 'off', autocomplete: 'off', spellcheck: 'false',
		placeholder: 'adcs://hub.example.org:1511', 'aria-label': 'Hub address', required: true });
	const favorites = h('div', { class: 'items' });

	if(api.can('favorite_hubs_view')) {
		api.get('favorite_hubs/0/500').then(hubs => replace(favorites,
			hubs.length ? h('h3', {}, 'Favorite hubs') : null,
			hubs.map(hub => h('button', { class: 'item', type: 'button', onclick: attempt(() => connect(hub.hub_url)) },
				h('span', { class: 'name' }, hub.name || hub.hub_url),
				h('span', { class: 'detail' }, hub.hub_url))))).catch(() => {});
	}

	return h('div', { class: 'pane' },
		h('a', { class: 'back', href: '#/hubs' }, '‹ Hubs'),
		h('h2', {}, 'Connect to a hub'),
		h('form', { class: 'row', onsubmit: attempt(async e => {
			e.preventDefault();
			await connect(address.value.trim());
		}) }, address, h('button', { class: 'primary' }, 'Connect')),
		favorites);
}

function userPanel(hub) {
	const users = new Map();
	const filter = h('input', { type: 'search', placeholder: 'Find a user', 'aria-label': 'Find a user' });
	const rows = h('div', { class: 'items' });
	let closed = false;
	let selected = null;

	const render = () => {
		const text = filter.value.trim().toLowerCase();
		const found = [...users.values()]
			.filter(u => !u.flags.includes('hidden') && (!text || u.nick.toLowerCase().includes(text)))
			.sort((a, b) => b.flags.includes('op') - a.flags.includes('op') || a.nick.localeCompare(b.nick));

		replace(rows, found.slice(0, MAX_USERS_SHOWN).map(u => {
			const row = h('div', { class: `user${u.flags.includes('op') ? ' op' : ''}${u.id === selected ? ' selected' : ''}` },
				h('button', { type: 'button', class: `item${u.flags.includes('ignored') ? ' ignored' : ''}`, onclick: () => {
					selected = u.id === selected ? null : u.id;
					render();
				} },
					h('span', { class: 'name' }, u.nick),
					h('span', { class: 'detail' }, formatBytes(u.share_size))));

			if(u.id === selected) {
				const other = !u.flags.includes('self');
				const ignored = u.flags.includes('ignored');
				row.append(h('div', { class: 'user-info' },
					u.description ? h('div', {}, u.description) : null,
					u.tag ? h('div', {}, u.tag) : null,
					ignored ? h('div', {}, 'You are ignoring this user.') : null,
					h('div', { class: 'actions wrap' },
						other && api.can('private_chat_edit') ?
							h('button', { type: 'button', onclick: attempt(() => openPrivateChat(u.cid, hub.hub_url)) }, 'Send a message') :
							null,
						other && api.can('filelists_edit') ?
							h('button', { type: 'button', onclick: attempt(() => openFileList({ cid: u.cid, hub_url: hub.hub_url })) }, 'Browse files') :
							null,
						other && api.can('settings_edit') ?
							h('button', { type: 'button', onclick: attempt(() => ignored ?
								api.remove(`users/ignores/${u.cid}`) :
								api.post(`users/ignores/${u.cid}`)) }, ignored ? 'Stop ignoring' : 'Ignore') :
							null)));
			}
			return row;
		}),
		found.length > MAX_USERS_SHOWN ? h('p', { class: 'empty' }, `${found.length - MAX_USERS_SHOWN} more; type a name to find them.`) : null);
	};
	const later = throttle(() => { if(!closed) { render(); } }, 1000);
	filter.addEventListener('input', render);

	const put = (user, id) => {
		if(id === hub.id) {
			users.set(user.id, user);
			later();
		}
	};
	const off = [
		api.on('hub_user_connected', put),
		api.on('hub_user_updated', put),
		api.on('hub_user_disconnected', (user, id) => {
			if(id === hub.id) {
				users.delete(user.id);
				later();
			}
		})
	];

	(async () => {
		await api.listen(`hubs/${hub.id}`, USER_EVENTS);
		for(const user of await api.get(`hubs/${hub.id}/users/0/${MAX_USERS}`)) {
			users.set(user.id, user);
		}
		if(!closed) {
			render();
		}
	})().catch(() => {});

	return {
		element: h('div', { class: 'users' }, filter, rows),
		destroy() {
			closed = true;
			later.cancel();
			off.forEach(f => f());
			api.unlisten(`hubs/${hub.id}`, USER_EVENTS);
		}
	};
}

function hubPane(hub) {
	const chat = chatView({ base: `hubs/${hub.id}`, kind: 'hub', id: hub.id, canSend: api.can('hubs_send') });
	const title = h('h2', {});
	const detail = h('div', { class: 'detail' });
	const prompt = h('div', { class: 'prompt' });
	const body = h('div', { class: 'hub-body' }, chat.element);
	let users = null;
	let promptState = null;

	const usersButton = h('button', { type: 'button', 'aria-pressed': 'false', onclick: () => {
		if(users) {
			users.destroy();
			users.element.remove();
			users = null;
		} else {
			users = userPanel(hub);
			body.append(users.element);
		}
		body.classList.toggle('with-users', !!users);
		usersButton.setAttribute('aria-pressed', String(!!users));
	} }, 'Users');

	const render = () => {
		title.textContent = hubName(hub);
		detail.textContent = [
			hub.connect_state?.str,
			hub.counts ? `${hub.counts.user_count} users, ${formatBytes(hub.counts.share_size)}` : null,
			hub.encryption ? (hub.encryption.trusted ? 'Encrypted' : 'Encrypted, not trusted') : null
		].filter(Boolean).join(' · ');

		// Redrawn only when the state changes, so that a password being typed stays.
		const state = hub.connect_state?.id;
		if(state === promptState) {
			return;
		}
		promptState = state;

		if(state === 'password' && api.can('hubs_edit')) {
			const password = h('input', { type: 'password', placeholder: 'Hub password', 'aria-label': 'Hub password', required: true });
			replace(prompt, h('form', { class: 'row', onsubmit: attempt(async e => {
				e.preventDefault();
				await api.post(`hubs/${hub.id}/password`, { password: password.value });
			}) }, password, h('button', { class: 'primary' }, 'Send password')));
		} else if(state === 'redirect' && api.can('hubs_edit')) {
			replace(prompt, h('div', { class: 'row' },
				h('span', {}, `The hub asks to move to ${hub.connect_state.data?.hub_url}`),
				h('button', { type: 'button', onclick: attempt(() => api.post(`hubs/${hub.id}/redirect`)) }, 'Follow')));
		} else {
			replace(prompt);
		}
	};
	render();

	if(!hub.counts) {
		api.get(`hubs/${hub.id}/counts`).then(counts => {
			hub.counts = counts;
			render();
		}).catch(() => {});
	}

	const element = h('div', { class: 'pane fill' },
		h('header', { class: 'pane-header' },
			h('a', { class: 'back', href: '#/hubs', 'aria-label': 'Back to the hubs' }, '‹'),
			h('div', { class: 'pane-title' }, title, detail),
			usersButton,
			api.can('hubs_edit') ? [
				h('button', { type: 'button', onclick: attempt(() => api.post(`hubs/${hub.id}/reconnect`)) }, 'Reconnect'),
				h('button', { type: 'button', onclick: attempt(async () => {
					if(confirm(`Disconnect from ${hubName(hub)}?`)) {
						await api.remove(`hubs/${hub.id}`);
					}
				}) }, 'Close')
			] : null),
		prompt,
		body);

	return {
		element,
		render,
		destroy() {
			chat.destroy();
			users?.destroy();
		}
	};
}

export function hubsView(container, arg) {
	const id = /^\d+$/.test(arg || '') ? Number(arg) : null;
	const hub = id !== null ? store.hubs.get(id) : null;
	const list = hubList(id);
	const pane = hub ? hubPane(hub) : null;

	const detail = pane ? pane.element :
		api.can('hubs_edit') ? connectPane() :
		h('div', { class: 'pane' }, h('p', { class: 'empty' }, 'Choose a hub.'));

	container.append(h('div', { class: `split${arg ? ' open' : ''}` }, list.element, h('section', { class: 'detail-column' }, detail)));

	const unwatch = watch((what, changedId) => {
		if(what !== 'hubs') {
			return;
		}

		list.render();
		if(changedId === id) {
			if(!store.hubs.has(id)) {
				location.hash = '#/hubs';
			} else {
				pane?.render();
			}
		}
	});

	return () => {
		unwatch();
		pane?.destroy();
	};
}
