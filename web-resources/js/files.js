// Copyright (C) 2026 iceman50
// Users' file lists: opening them, going through the folders and downloading from them.

import { api, ApiError } from './api.js';
import { h, replace, formatBytes, attempt, toast, throttle } from './dom.js';

const MAX_ITEMS = 2000;
const LIST_EVENTS = ['filelist_created', 'filelist_updated', 'filelist_removed'];
const DUPES = { share_full: 'Shared', share_partial: 'Partly shared', queue_full: 'Queued', share_queue: 'Shared and queued' };

const listName = list => list.user.flags.includes('self') ? 'My own files' : list.user.nicks || list.id;

// Open the user's list (or go to the one that is open) at the folder, and show it.
export async function openFileList(user, directory = '/') {
	try {
		await api.post('filelists', { user: { cid: user.cid, hub_url: user.hub_url }, directory });
	} catch(e) {
		if(!(e instanceof ApiError) || e.code !== 409) {
			throw e;
		}
		if(directory !== '/') {
			await api.post(`filelists/${user.cid}/directory`, { list_path: directory });
		}
	}
	location.hash = `#/files/${user.cid}`;
}

async function openOwnList() {
	let id;
	try {
		id = (await api.post('filelists/self', {})).id;
	} catch(e) {
		if(!(e instanceof ApiError) || e.code !== 409) {
			throw e;
		}
		id = (await api.get('filelists')).find(list => list.user.flags.includes('self'))?.id;
	}
	if(id) {
		location.hash = `#/files/${id}`;
	}
}

function openLists(selected) {
	const items = h('div', { class: 'items' });
	let closed = false;

	const refresh = throttle(() => {
		api.get('filelists').then(lists => {
			if(closed) {
				return;
			}
			replace(items,
				lists.map(list => h('a', { class: `item${list.id === selected ? ' selected' : ''}`, href: `#/files/${list.id}` },
					h('span', { class: 'name' }, listName(list)),
					h('span', { class: 'detail' }, list.state.id === 'loaded' ? formatBytes(list.total_size) : list.state.str))),
				lists.length ? null : h('p', { class: 'empty' }, 'No file lists are open. Open one from a hub\'s user list or from a search result.'));
		}).catch(() => {});
	}, 1000);

	const off = LIST_EVENTS.map(name => api.on(name, () => refresh()));
	api.listen('filelists', LIST_EVENTS).catch(() => {});
	refresh();

	return {
		element: h('aside', { class: 'list' },
			items,
			api.can('filelists_edit') ?
				h('button', { type: 'button', class: 'add', onclick: attempt(openOwnList) }, 'Browse my own files') :
				null),
		destroy() {
			closed = true;
			refresh.cancel();
			off.forEach(f => f());
			api.unlisten('filelists', LIST_EVENTS);
		}
	};
}

function listPane(id) {
	const title = h('h2', {}, 'File list');
	const detail = h('div', { class: 'detail' });
	const path = h('div', { class: 'crumbs' });
	const items = h('div', { class: 'items files' });
	let list = null;
	let closed = false;

	const goTo = directory => attempt(() => api.post(`filelists/${id}/directory`, { list_path: directory }));

	const download = (item, folder) => attempt(async () => {
		const user = { cid: list.user.cid, hub_url: list.user.hub_url };
		if(folder) {
			await api.post('filelists/directory_downloads', { user, list_path: item.path });
		} else {
			await api.post('queue/bundles/file', { user, tth: item.tth, size: item.size, target_name: item.name });
		}
		toast(`Added to the queue: ${item.name}`);
	});

	const crumbs = listPath => {
		const parts = listPath.split('/').filter(Boolean);
		const links = [h('button', { type: 'button', class: 'crumb', onclick: goTo('/') }, 'Top')];
		parts.forEach((part, i) => {
			links.push('›', h('button', { type: 'button', class: 'crumb', onclick: goTo(`/${parts.slice(0, i + 1).join('/')}/`) }, part));
		});
		replace(path, links);
	};

	const render = data => {
		crumbs(data.list_path);

		const own = list.user.flags.includes('self');
		const sorted = data.items.sort((a, b) =>
			(b.type.id === 'directory') - (a.type.id === 'directory') || a.name.localeCompare(b.name));

		replace(items,
			sorted.map(item => {
				const folder = item.type.id === 'directory';
				return h('div', { class: 'result' },
					h('div', { class: 'info' },
						folder ?
							h('button', { type: 'button', class: 'folder', onclick: goTo(item.path) }, '📁 ', item.name) :
							h('div', { class: 'name' }, item.name),
						h('div', { class: 'detail' }, [formatBytes(item.size), folder ? item.type.str : DUPES[item.dupe?.id]].filter(Boolean).join(' · '))),
					!own && api.can('download') ? h('button', { type: 'button', onclick: download(item, folder) }, 'Download') : null);
			}),
			sorted.length ? null : h('p', { class: 'empty' }, 'This folder is empty.'),
			data.items.length >= MAX_ITEMS ? h('p', { class: 'empty' }, `Only ${MAX_ITEMS} entries of this folder are shown.`) : null);
	};

	const refresh = throttle(async () => {
		try {
			list = await api.get(`filelists/${id}`);
		} catch(e) {
			if(!closed) {
				replace(items, h('p', { class: 'empty' }, 'This file list is not open.'));
			}
			return;
		}
		if(closed) {
			return;
		}

		title.textContent = listName(list);
		detail.textContent = [
			list.state.id === 'loaded' ? null : list.state.str,
			list.user.hub_names,
			list.total_size ? `${formatBytes(list.total_size)} shared` : null
		].filter(Boolean).join(' · ');

		try {
			const data = await api.get(`filelists/${id}/items/0/${MAX_ITEMS}`);
			if(!closed) {
				render(data);
			}
		} catch(e) {
			// Nothing to show until the list has arrived.
			if(!closed) {
				replace(items, h('p', { class: 'empty' }, list.state.str || e.message));
			}
		}
	}, 500);

	const off = [
		api.on('filelist_updated', (data, changed) => {
			if(changed === id) {
				refresh();
			}
		}),
		api.on('filelist_removed', removed => {
			if(removed.id === id) {
				location.hash = '#/files';
			}
		})
	];
	api.listen(`filelists/${id}`, ['filelist_updated']).catch(() => {});
	refresh();

	return {
		element: h('div', { class: 'pane fill' },
			h('header', { class: 'pane-header' },
				h('a', { class: 'back', href: '#/files', 'aria-label': 'Back to the file lists' }, '‹'),
				h('div', { class: 'pane-title' }, title, detail),
				api.can('filelists_edit') ?
					h('button', { type: 'button', onclick: attempt(() => api.remove(`filelists/${id}`)) }, 'Close') :
					null),
			path,
			h('div', { class: 'scroll' }, items)),
		destroy() {
			closed = true;
			refresh.cancel();
			off.forEach(f => f());
			api.unlisten(`filelists/${id}`, ['filelist_updated']);
		}
	};
}

export function filesView(container, arg) {
	const lists = openLists(arg);
	const pane = /^[A-Z2-7]{39}$/.test(arg || '') ? listPane(arg) : null;

	container.append(h('div', { class: `split${pane ? ' open' : ''}` },
		lists.element,
		h('section', { class: 'detail-column' }, pane ? pane.element : h('div', { class: 'pane' }, h('p', { class: 'empty' }, 'Choose a file list.')))));

	return () => {
		lists.destroy();
		pane?.destroy();
	};
}
