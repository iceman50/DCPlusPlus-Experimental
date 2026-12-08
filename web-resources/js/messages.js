// Copyright (C) 2026 iceman50
// Private chats.

import { api } from './api.js';
import { h, replace, attempt } from './dom.js';
import { store, watch, unreadOf, chatName } from './store.js';
import { chatView } from './chat.js';

export async function openPrivateChat(cid, hubUrl) {
	if(!store.chats.has(cid)) {
		try {
			const chat = await api.post('private_chat', { user: { cid, hub_url: hubUrl } });
			store.chats.set(chat.id, chat);
		} catch(e) {
			// Somebody else opened it in the meantime.
			if(e.code !== 409) {
				throw e;
			}
			store.chats.set(cid, await api.get(`private_chat/${cid}`));
		}
	}
	location.hash = `#/messages/${cid}`;
}

export function messagesView(container, cid) {
	const chat = cid ? store.chats.get(cid) : null;
	const items = h('div', { class: 'items' });

	const renderList = () => replace(items,
		[...store.chats.values()].map(c => h('a', { class: `item${c.id === cid ? ' selected' : ''}`, href: `#/messages/${c.id}` },
			h('span', { class: `dot ${c.user.flags?.includes('offline') ? '' : 'connected'}` }),
			h('span', { class: 'name' }, chatName(c)),
			h('span', { class: 'detail' }, c.user.hub_names),
			unreadOf(c) && c.id !== cid ? h('span', { class: 'badge' }, unreadOf(c)) : null)),
		store.chats.size ? null : h('p', { class: 'empty' }, 'No private chats. Choose a user in a hub to start one.'));
	renderList();

	const title = h('h2', {});
	const detail = h('div', { class: 'detail' });
	const renderTitle = () => {
		title.textContent = chatName(chat);
		detail.textContent = chat.user.flags?.includes('offline') ? 'Offline' : chat.user.hub_names || '';
	};

	let view = null;
	let pane;
	if(chat) {
		view = chatView({ base: `private_chat/${cid}`, kind: 'private_chat', id: cid, canSend: api.can('private_chat_send') });
		renderTitle();
		pane = h('div', { class: 'pane fill' },
			h('header', { class: 'pane-header' },
				h('a', { class: 'back', href: '#/messages', 'aria-label': 'Back to the chats' }, '‹'),
				h('div', { class: 'pane-title' }, title, detail),
				api.can('private_chat_edit') ?
					h('button', { type: 'button', onclick: attempt(async () => {
						await api.remove(`private_chat/${cid}`);
						location.hash = '#/messages';
					}) }, 'Close') : null),
			view.element);
	} else {
		pane = h('div', { class: 'pane' }, h('p', { class: 'empty' }, store.chats.size ? 'Choose a chat.' : ''));
	}

	container.append(h('div', { class: `split${chat ? ' open' : ''}` },
		h('aside', { class: 'list' }, items),
		h('section', { class: 'detail-column' }, pane)));

	const unwatch = watch((what, changedId) => {
		if(what !== 'chats') {
			return;
		}

		renderList();
		if(chat && changedId === cid) {
			if(!store.chats.has(cid)) {
				location.hash = '#/messages';
			} else {
				renderTitle();
			}
		}
	});

	return () => {
		unwatch();
		view?.destroy();
	};
}
