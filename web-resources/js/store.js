// Copyright (C) 2026 iceman50
// What the whole page knows: the open hubs, the private chats and the transfer speeds.
// Views ask to be told about changes with watch().

import { api } from './api.js';

export const store = {
	hubs: new Map(),
	chats: new Map(),
	stats: {},
	away: false
};

const watchers = new Set();

export function watch(f) {
	watchers.add(f);
	return () => watchers.delete(f);
}

export function changed(what, id) {
	for(const f of [...watchers]) {
		f(what, id);
	}
}

export function unreadOf(item) {
	const unread = item.message_counts?.unread;
	return unread ? unread.user + unread.bot : 0;
}

export const chatName = chat => chat.user.nicks || chat.user.cid;

// Wire the events once; they arrive after load() has asked the server for them.
let wired = false;

function wire() {
	if(wired) {
		return;
	}
	wired = true;

	const update = (map, kind) => (data, id) => {
		const item = map.get(id);
		if(item) {
			Object.assign(item, data);
			changed(kind, id);
		}
	};

	api.on('hub_created', hub => {
		store.hubs.set(hub.id, hub);
		changed('hubs', hub.id);
	});
	api.on('hub_removed', hub => {
		store.hubs.delete(hub.id);
		changed('hubs', hub.id);
	});
	api.on('hub_updated', update(store.hubs, 'hubs'));
	api.on('hub_counts_updated', (counts, id) => update(store.hubs, 'hubs')({ counts }, id));

	api.on('private_chat_created', chat => {
		store.chats.set(chat.id, chat);
		changed('chats', chat.id);
	});
	api.on('private_chat_removed', chat => {
		store.chats.delete(chat.id);
		changed('chats', chat.id);
	});
	api.on('private_chat_updated', update(store.chats, 'chats'));

	// Only what changed is sent.
	api.on('transfer_statistics', stats => {
		Object.assign(store.stats, stats);
		changed('stats');
	});

	api.on('away_state', state => {
		store.away = state.id !== 'off';
		changed('away');
	});
}

export async function load() {
	wire();
	store.hubs.clear();
	store.chats.clear();
	store.stats = {};

	const jobs = [];
	if(api.can('hubs_view')) {
		jobs.push((async () => {
			await api.listen('hubs', ['hub_created', 'hub_removed', 'hub_updated', 'hub_counts_updated', 'hub_message', 'hub_status']);
			for(const hub of await api.get('hubs')) {
				store.hubs.set(hub.id, hub);
			}
		})());
	}

	if(api.can('private_chat_view')) {
		jobs.push((async () => {
			await api.listen('private_chat', ['private_chat_created', 'private_chat_removed', 'private_chat_updated',
				'private_chat_message', 'private_chat_status']);
			for(const chat of await api.get('private_chat')) {
				store.chats.set(chat.id, chat);
			}
		})());
	}

	if(api.can('transfers')) {
		jobs.push((async () => {
			await api.listen('transfers', ['transfer_statistics']);
			store.stats = await api.get('transfers/stats');
		})());
	}

	jobs.push((async () => {
		await api.listen('system', ['away_state']).catch(() => {});
		store.away = (await api.get('system/away')).id !== 'off';
	})());

	await Promise.all(jobs);
}
