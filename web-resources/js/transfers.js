// Copyright (C) 2026 iceman50
// The transfers going on now, in both directions.

import { api } from './api.js';
import { h, replace, formatBytes, formatSpeed, formatDuration, attempt, throttle } from './dom.js';

const EVENTS = ['transfer_added', 'transfer_updated', 'transfer_removed'];

export function transfersView(container) {
	const items = h('div', { class: 'items' });
	let closed = false;

	const row = t => {
		const done = t.size > 0 ? Math.min(1, Math.max(0, t.bytes_transferred / t.size)) : 0;
		const bar = h('div', { class: 'bar-fill' });
		bar.style.width = `${(done * 100).toFixed(1)}%`;
		const running = t.status.id === 'running';

		return h('div', { class: `bundle${t.download ? '' : ' upload'}` },
			h('div', { class: 'info' },
				h('div', { class: 'name' }, t.download ? '↓ ' : '↑ ', t.name || 'Waiting for a file'),
				h('div', { class: 'detail' }, [
					t.user?.nicks,
					t.status.str,
					t.size > 0 ? `${formatBytes(Math.max(0, t.bytes_transferred))} of ${formatBytes(t.size)}` : null,
					running && t.speed > 0 ? formatSpeed(t.speed) : null,
					running ? formatDuration(t.seconds_left) : null,
					t.encryption ? 'Encrypted' : null
				].filter(Boolean).join(' · ')),
				running ? h('div', { class: 'bar' }, bar) : null),
			h('div', { class: 'actions' },
				h('button', { type: 'button', onclick: attempt(() => api.post(`transfers/${t.id}/disconnect`)) }, 'Disconnect')));
	};

	const refresh = throttle(() => {
		api.get('transfers').then(list => {
			if(closed) {
				return;
			}

			// What moves first, downloads before uploads, and otherwise the order they started in.
			list.sort((a, b) => (b.status.id === 'running') - (a.status.id === 'running') || b.download - a.download || a.id - b.id);
			replace(items, list.map(row), list.length ? null : h('p', { class: 'empty' }, 'Nothing is being transferred.'));
		}).catch(() => {});
	}, 1000);

	const off = EVENTS.map(name => api.on(name, () => refresh()));
	api.listen('transfers', EVENTS).catch(() => {});
	refresh();

	container.append(h('div', { class: 'page' }, h('div', { class: 'row toolbar' }, h('h2', {}, 'Transfers')), items));

	return () => {
		closed = true;
		refresh.cancel();
		off.forEach(f => f());
		api.unlisten('transfers', EVENTS);
	};
}
