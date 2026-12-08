// Copyright (C) 2026 iceman50
// The message list and the input box, for a hub and for a private chat alike.

import { api } from './api.js';
import { h, formatTime, linkify, attempt, toast, throttle } from './dom.js';

const MAX_SHOWN = 500;
const drafts = new Map();

function line(message) {
	if(message.from === undefined) {
		return h('div', { class: `message status ${message.severity || ''}` },
			h('time', {}, formatTime(message.time)),
			h('span', { class: 'text' }, linkify(message.text)));
	}

	const flags = message.from.flags || [];
	const who = message.from.nick || '';
	const classes = ['message'];
	for(const flag of ['self', 'op', 'bot']) {
		if(flags.includes(flag)) {
			classes.push(flag);
		}
	}
	if(message.has_mention) {
		classes.push('mention');
	}

	return h('div', { class: classes.join(' ') },
		h('time', {}, formatTime(message.time)),
		message.third_person ?
			h('span', { class: 'text action' }, h('span', { class: 'nick' }, who), ' ', linkify(message.text)) :
			[h('span', { class: 'nick' }, who), h('span', { class: 'text' }, linkify(message.text))]);
}

// base: "hubs/<id>" or "private_chat/<cid>"; kind: "hub" or "private_chat".
export function chatView({ base, kind, id, canSend }) {
	const list = h('div', { class: 'messages', role: 'log', 'aria-live': 'polite' });
	const shown = new Set();
	let loaded = false;
	let early = [];
	let closed = false;

	const atBottom = () => list.scrollHeight - list.scrollTop - list.clientHeight < 60;
	const toBottom = () => { list.scrollTop = list.scrollHeight; };

	const markRead = throttle(() => {
		if(!closed && document.visibilityState === 'visible') {
			api.post(`${base}/messages/read`).catch(() => {});
		}
	}, 1000);

	const show = message => {
		if(shown.has(message.id)) {
			return;
		}
		shown.add(message.id);

		const stick = atBottom();
		list.append(line(message));
		while(list.childElementCount > MAX_SHOWN) {
			list.firstElementChild.remove();
		}
		if(stick) {
			toBottom();
		}
	};

	// Messages that arrive while the old ones are fetched are shown after them.
	const arrived = (message, from) => {
		if(from !== id) {
			return;
		}

		if(loaded) {
			show(message);
			markRead();
		} else {
			early.push(message);
		}
	};

	const off = [api.on(`${kind}_message`, arrived), api.on(`${kind}_status`, arrived)];
	const visible = () => markRead();
	document.addEventListener('visibilitychange', visible);

	api.get(`${base}/messages/200`).then(messages => {
		if(closed) {
			return;
		}

		loaded = true;
		// The history says what each entry is; events carry the entry itself.
		messages.map(m => m.chat_message || m.log_message).concat(early).forEach(show);
		early = [];
		toBottom();
		markRead();
	}).catch(e => toast(e.message));

	const input = h('textarea', {
		rows: 1,
		placeholder: canSend ? 'Message' : 'You can read this chat but not write in it',
		'aria-label': 'Message',
		disabled: !canSend,
		value: drafts.get(base) || '',
		oninput: () => drafts.set(base, input.value),
		onkeydown: e => {
			if(e.key === 'Enter' && !e.shiftKey && !e.isComposing) {
				e.preventDefault();
				form.requestSubmit();
			}
		}
	});

	let sending = false;
	const form = h('form', {
		class: 'composer',
		onsubmit: attempt(async e => {
			e.preventDefault();
			let text = input.value.trim();
			if(!text || sending) {
				return;
			}

			const data = {};
			if(text.startsWith('/me ')) {
				text = text.slice(4);
				data.third_person = true;
			}

			sending = true;
			try {
				await api.post(`${base}/chat_message`, { ...data, text });
			} finally {
				sending = false;
			}

			input.value = '';
			drafts.delete(base);
			if(text.startsWith('/')) {
				toast('Commands go to connected programs only; nothing was posted in the chat');
			}
		})
	}, input, h('button', { class: 'primary', disabled: !canSend }, 'Send'));

	return {
		element: h('div', { class: 'chat' }, list, form),
		destroy() {
			closed = true;
			markRead.cancel();
			off.forEach(f => f());
			document.removeEventListener('visibilitychange', visible);
		}
	};
}
