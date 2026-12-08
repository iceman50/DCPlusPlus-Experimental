// Copyright (C) 2026 iceman50
// The accounts that can sign in to this web interface (administrators only).

import { api } from './api.js';
import { h, replace, field, formatTime, attempt, toast, throttle } from './dom.js';

const EVENTS = ['web_user_added', 'web_user_updated', 'web_user_removed'];

const PERMISSIONS = [
	['admin', 'Administrator (everything)'],
	['hubs_view', 'See hubs and their chat'],
	['hubs_send', 'Write in hubs'],
	['hubs_edit', 'Connect to and close hubs'],
	['private_chat_view', 'See private messages'],
	['private_chat_send', 'Send private messages'],
	['private_chat_edit', 'Open and close private chats'],
	['search', 'Search'],
	['download', 'Download'],
	['queue_view', 'See the queue'],
	['queue_edit', 'Change the queue'],
	['transfers', 'See and disconnect transfers'],
	['filelists_view', 'See file lists'],
	['filelists_edit', 'Open and close file lists'],
	['view_file_view', 'See viewed files'],
	['view_file_edit', 'View files'],
	['favorite_hubs_view', 'See favorite hubs'],
	['favorite_hubs_edit', 'Change favorite hubs'],
	['share_view', 'See the share'],
	['share_edit', 'Change and refresh the share'],
	['filesystem_view', 'Browse the computer\'s folders'],
	['filesystem_edit', 'Create folders on the computer'],
	['settings_view', 'See the settings'],
	['settings_edit', 'Change the settings and ignore users'],
	['events_view', 'See the event log'],
	['events_edit', 'Clear the event log']
];

// The form that adds an account, or changes the one given.
function editor(user, done) {
	const name = h('input', { type: 'text', autocomplete: 'off', autocapitalize: 'off', spellcheck: 'false', required: true,
		pattern: '[A-Za-z0-9_]+', value: user?.username || '', disabled: !!user });
	const password = h('input', { type: 'password', autocomplete: 'new-password', required: !user,
		placeholder: user ? 'Unchanged' : '' });
	const boxes = PERMISSIONS.map(([id, text]) => {
		const box = h('input', { type: 'checkbox', checked: !!user?.permissions.includes(id) });
		return { id, box, label: h('label', { class: 'check' }, box, text) };
	});

	return h('form', { class: 'form card', onsubmit: attempt(async e => {
		e.preventDefault();
		const permissions = boxes.filter(b => b.box.checked).map(b => b.id);
		if(user) {
			const body = { permissions };
			if(password.value) {
				body.password = password.value;
			}
			await api.patch(`web_users/${user.username}`, body);
		} else {
			await api.post('web_users', { username: name.value.trim(), password: password.value, permissions });
		}
		toast('Saved');
		done();
	}) },
		h('h3', {}, user ? `Change “${user.username}”` : 'Add an account'),
		field('Username (letters, digits and underscores)', name),
		field('Password', password),
		h('fieldset', {}, h('legend', {}, 'May'), boxes.map(b => b.label)),
		h('div', { class: 'actions' },
			h('button', { class: 'primary' }, 'Save'),
			h('button', { type: 'button', onclick: done }, 'Cancel')));
}

export function accountsView(container) {
	const items = h('div', { class: 'items' });
	const form = h('div', {});
	let closed = false;

	const close = () => replace(form);
	const open = user => {
		replace(form, editor(user, close));
		form.scrollIntoView({ block: 'nearest' });
	};

	const row = user => {
		const own = user.username === api.login.user.username;
		return h('div', { class: 'bundle' },
			h('div', { class: 'info' },
				h('div', { class: 'name' }, user.username, own ? ' (you)' : ''),
				h('div', { class: 'detail' }, [
					user.permissions.includes('admin') ? 'Administrator' : `${user.permissions.length} permissions`,
					user.active_sessions ? 'Signed in' : null,
					user.last_login ? `Last sign-in ${formatTime(user.last_login)}` : 'Never signed in'
				].filter(Boolean).join(' · '))),
			h('div', { class: 'actions' },
				h('button', { type: 'button', onclick: () => open(user) }, 'Change'),
				own ? null : h('button', { type: 'button', onclick: attempt(async () => {
					if(confirm(`Remove the account “${user.username}”?`)) {
						await api.remove(`web_users/${user.username}`);
					}
				}) }, 'Remove')));
	};

	const refresh = throttle(() => {
		api.get('web_users').then(users => {
			if(!closed) {
				users.sort((a, b) => a.username.localeCompare(b.username));
				replace(items, users.map(row));
			}
		}).catch(() => {});
	}, 500);

	const off = EVENTS.map(name => api.on(name, () => refresh()));
	api.listen('web_users', EVENTS).catch(() => {});
	refresh();

	container.append(h('div', { class: 'page' },
		h('div', { class: 'row toolbar' },
			h('h2', {}, 'Web accounts'),
			h('button', { type: 'button', class: 'primary', onclick: () => open(null) }, 'Add')),
		form,
		items));

	return () => {
		closed = true;
		refresh.cancel();
		off.forEach(f => f());
		api.unlisten('web_users', EVENTS);
	};
}
