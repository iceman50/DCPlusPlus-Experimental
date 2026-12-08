// Copyright (C) 2026 iceman50
// The shared folders: adding, renaming, removing and refreshing them.

import { api } from './api.js';
import { h, replace, formatBytes, attempt, toast, throttle } from './dom.js';

const ROOT_EVENTS = ['share_root_created', 'share_root_updated', 'share_root_removed'];
const REFRESH_EVENTS = ['share_refresh_started', 'share_refresh_completed'];
const REFRESH_RESULTS = {
	started: 'Refreshing…',
	queued: 'The refresh starts when the one running is done.',
	exists: 'That refresh is waiting already.'
};

// Choosing a folder of the computer the client runs on.
function folderPicker(choose) {
	const element = h('div', { class: 'picker', hidden: true });

	const show = attempt(async path => {
		const entries = await api.post('filesystem/list_items', { path, directories_only: true });
		const up = path.replace(/[^\\/]+[\\/]?$/, '');
		const names = entries.map(e => e.name).sort((a, b) => a.localeCompare(b));
		element.hidden = false;
		replace(element,
			h('div', { class: 'row' },
				h('span', { class: 'name' }, path || 'This computer'),
				path ? h('button', { type: 'button', onclick: () => show(up === path ? '' : up) }, 'Up') : null,
				path ? h('button', { type: 'button', class: 'primary', onclick: () => {
					element.hidden = true;
					choose(path);
				} }, 'Choose') : null),
			h('div', { class: 'items' }, names.map(name => h('button', { type: 'button', class: 'item', onclick: () => {
				show(path ? `${path}${name}\\` : name);
			} }, h('span', { class: 'name' }, '📁 ', name)))));
	});

	return { element, open: () => show('') };
}

function addForm() {
	const path = h('input', { type: 'text', autocapitalize: 'off', autocomplete: 'off', spellcheck: 'false',
		placeholder: 'D:\\Shared\\Music', 'aria-label': 'Folder to share', required: true });
	const name = h('input', { type: 'text', autocomplete: 'off', placeholder: 'Name shown to others (optional)', 'aria-label': 'Name shown to others' });
	const picker = folderPicker(chosen => { path.value = chosen; });

	return h('div', {},
		h('h3', {}, 'Share a folder'),
		h('form', { class: 'row wrap', onsubmit: attempt(async e => {
			e.preventDefault();
			await api.post('share_roots', { path: path.value.trim(), virtual_name: name.value.trim() });
			path.value = '';
			name.value = '';
			picker.element.hidden = true;
		}) },
			path,
			api.can('filesystem_view') ? h('button', { type: 'button', onclick: picker.open }, 'Browse…') : null,
			name,
			h('button', { class: 'primary' }, 'Share')),
		picker.element);
}

export function shareView(container) {
	const edit = api.can('share_edit');
	const items = h('div', { class: 'items' });
	const summary = h('p', { class: 'status-line' });
	let closed = false;

	const row = root => h('div', { class: 'bundle' },
		h('div', { class: 'info' },
			h('div', { class: 'name' }, root.virtual_name),
			h('div', { class: 'detail' }, [formatBytes(root.size), root.type.str, root.status.id === 'normal' ? null : root.status.str].filter(Boolean).join(' · ')),
			h('div', { class: 'detail path' }, root.path)),
		edit ? h('div', { class: 'actions' },
			h('button', { type: 'button', onclick: attempt(async () => {
				const result = await api.post('share/refresh/paths', { paths: [root.path] });
				toast(REFRESH_RESULTS[result.result]);
			}) }, 'Refresh'),
			h('button', { type: 'button', onclick: attempt(async () => {
				const name = prompt('Name shown to others', root.virtual_name)?.trim();
				if(name && name !== root.virtual_name) {
					await api.patch(`share_roots/${root.id}`, { virtual_name: name });
				}
			}) }, 'Rename'),
			h('button', { type: 'button', onclick: attempt(async () => {
				if(confirm(`Stop sharing “${root.virtual_name}” (${root.path})? The files stay on the disk.`)) {
					await api.remove(`share_roots/${root.id}`);
				}
			}) }, 'Remove')) : null);

	const refresh = throttle(() => {
		Promise.all([api.get('share_roots'), api.get('share/stats'), api.get('share/refresh/tasks')]).then(([roots, stats, tasks]) => {
			if(closed) {
				return;
			}

			roots.sort((a, b) => a.virtual_name.localeCompare(b.virtual_name));
			replace(items, roots.map(row), roots.length ? null : h('p', { class: 'empty' }, 'Nothing is shared.'));
			summary.textContent = [
				stats ? `${formatBytes(stats.total_size)} in ${stats.total_file_count} files` : null,
				tasks.length ? 'Refreshing…' : null
			].filter(Boolean).join(' · ');
		}).catch(() => {});
	}, 1000);

	const off = [...ROOT_EVENTS, ...REFRESH_EVENTS].map(name => api.on(name, () => refresh()));
	api.listen('share_roots', ROOT_EVENTS).catch(() => {});
	api.listen('share', REFRESH_EVENTS).catch(() => {});
	refresh();

	container.append(h('div', { class: 'page' },
		h('div', { class: 'row toolbar' },
			h('h2', {}, 'Share'),
			edit ? h('div', { class: 'actions' },
				h('button', { type: 'button', onclick: attempt(async () => {
					const result = await api.post('share/refresh', {});
					toast(REFRESH_RESULTS[result.result]);
				}) }, 'Refresh all'),
				h('button', { type: 'button', onclick: attempt(() => api.remove('share/refresh')) }, 'Stop')) : null),
		summary,
		items,
		edit ? addForm() : null));

	return () => {
		closed = true;
		refresh.cancel();
		off.forEach(f => f());
		api.unlisten('share_roots', ROOT_EVENTS);
		api.unlisten('share', REFRESH_EVENTS);
	};
}
