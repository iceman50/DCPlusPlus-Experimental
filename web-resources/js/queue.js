// The download queue.

import { api } from './api.js';
import { h, replace, formatBytes, formatSpeed, attempt, throttle } from './dom.js';

const MAX_BUNDLES = 500;
const EVENTS = ['queue_bundle_added', 'queue_bundle_removed', 'queue_bundle_updated'];
const PRIORITIES = [[1, 'Paused'], [2, 'Lowest'], [3, 'Low'], [4, 'Normal'], [5, 'High'], [6, 'Highest']];

function formatDuration(seconds) {
	if(!(seconds > 0)) {
		return '';
	}
	const minutes = Math.floor(seconds / 60);
	if(minutes >= 60) {
		return `${Math.floor(minutes / 60)} h ${minutes % 60} min left`;
	}
	return minutes ? `${minutes} min left` : `${seconds} s left`;
}

// A row is made once and then only filled in, so that an open priority list isn't pulled away.
function createRow(id) {
	const name = h('div', { class: 'name' });
	const detail = h('div', { class: 'detail' });
	const path = h('div', { class: 'detail path' });
	const bar = h('div', { class: 'bar-fill' });
	const priority = api.can('queue_edit') ?
		h('select', { 'aria-label': 'Priority', onchange: attempt(async () => {
			await api.post(`queue/bundles/${id}/priority`, { priority: Number(priority.value) });
		}) }, PRIORITIES.map(([value, text]) => h('option', { value }, text))) :
		null;
	// A folder entry can hold several downloads; say so before it is removed.
	let contents = '';
	const remove = api.can('queue_edit') ?
		h('button', { type: 'button', onclick: attempt(async () => {
			const what = contents ? `“${name.textContent}” (${contents})` : `“${name.textContent}”`;
			const question = element.dataset.completed ?
				`Remove ${what} from the list? The downloaded files are kept.` :
				`Remove ${what} from the queue?`;
			if(confirm(question)) {
				await api.post(`queue/bundles/${id}/remove`, { remove_finished: false });
			}
		}) }, 'Remove') :
		null;

	const element = h('div', { class: 'bundle' },
		h('div', { class: 'info' }, name, detail, h('div', { class: 'bar' }, bar), path),
		h('div', { class: 'actions' }, priority, remove));

	return {
		element,
		update(bundle) {
			const completed = !!bundle.status?.completed;
			const part = bundle.size > 0 ? Math.min(1, bundle.downloaded_bytes / bundle.size) : (completed ? 1 : 0);

			contents = bundle.type?.id === 'directory' ? bundle.type.str : '';
			name.textContent = bundle.name;
			detail.textContent = [
				contents,
				bundle.status?.str,
				`${formatBytes(bundle.downloaded_bytes)} of ${formatBytes(bundle.size)}`,
				bundle.speed > 0 ? formatSpeed(bundle.speed) : null,
				completed ? null : formatDuration(bundle.seconds_left),
				completed ? null : bundle.sources?.total ? bundle.sources.str : 'No sources'
			].filter(Boolean).join(' · ');
			path.textContent = bundle.target;
			bar.style.width = `${(part * 100).toFixed(1)}%`;

			if(completed) {
				element.dataset.completed = '1';
			} else {
				delete element.dataset.completed;
			}
			if(priority) {
				priority.hidden = completed;
				if(document.activeElement !== priority) {
					priority.value = String(bundle.priority?.id ?? 4);
				}
			}
		}
	};
}

export function queueView(container) {
	const rows = new Map();
	const items = h('div', { class: 'items bundles' });
	const empty = h('p', { class: 'empty', hidden: true }, 'The queue is empty.');
	let closed = false;

	const refresh = throttle(() => {
		api.get(`queue/bundles/0/${MAX_BUNDLES}`).then(bundles => {
			if(closed) {
				return;
			}

			const seen = new Set();
			bundles.forEach((bundle, i) => {
				seen.add(bundle.id);
				if(!rows.has(bundle.id)) {
					rows.set(bundle.id, createRow(bundle.id));
				}

				const row = rows.get(bundle.id);
				row.update(bundle);
				if(items.children[i] !== row.element) {
					items.insertBefore(row.element, items.children[i] || null);
				}
			});

			for(const [id, row] of rows) {
				if(!seen.has(id)) {
					row.element.remove();
					rows.delete(id);
				}
			}
			empty.hidden = bundles.length > 0;
		}).catch(() => {});
	}, 1000);

	const off = EVENTS.map(name => api.on(name, () => refresh()));
	api.listen('queue', EVENTS).catch(() => {});
	refresh();

	replace(container, h('div', { class: 'page' },
		h('div', { class: 'row toolbar' },
			h('h2', {}, 'Queue'),
			api.can('queue_edit') ?
				h('button', { type: 'button', onclick: attempt(() => api.post('queue/bundles/remove_completed')) }, 'Clear finished') :
				null),
		empty,
		items));

	return () => {
		closed = true;
		refresh.cancel();
		off.forEach(f => f());
		api.unlisten('queue', EVENTS);
	};
}
