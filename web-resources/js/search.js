// Copyright (C) 2026 iceman50
// Searching the hubs. The search and its results are kept while other pages are looked at.

import { api, ApiError } from './api.js';
import { h, replace, formatBytes, attempt, toast, throttle } from './dom.js';
import { openFileList } from './files.js';

const MAX_RESULTS = 200;
const EVENTS = ['search_result_added', 'search_result_updated', 'search_hub_searches_sent'];
const DUPES = { share_full: 'Shared', share_partial: 'Partly shared', queue_full: 'Queued', share_queue: 'Shared and queued' };

const search = { instance: null, pattern: '', type: 'any', results: [], status: '', queued: new Set() };
let types = null;

export function resetSearch() {
	search.instance = null;
	search.results = [];
	search.status = '';
	search.queued.clear();
	types = null;
}

// The events of a search are asked for on that search.
const listen = () => api.listen(`search/${search.instance}`, EVENTS);

async function newInstance() {
	search.instance = (await api.post('search', {})).id;
	await listen();
}

async function send() {
	const body = { query: { pattern: search.pattern, file_type: search.type } };
	if(search.instance === null) {
		await newInstance();
	}

	try {
		return await api.post(`search/${search.instance}/hub_search`, body);
	} catch(e) {
		// Searches that nobody has looked at for a while are removed.
		if(!(e instanceof ApiError) || e.code !== 404) {
			throw e;
		}
		await newInstance();
		return api.post(`search/${search.instance}/hub_search`, body);
	}
}

export function searchView(container) {
	let closed = false;
	const status = h('p', { class: 'status-line', role: 'status' }, search.status);
	const results = h('div', { class: 'items results' });

	const setStatus = text => {
		search.status = text;
		status.textContent = text;
	};

	const download = result => attempt(async () => {
		await api.post(`search/${search.instance}/results/${result.id}/download`, {});
		search.queued.add(result.id);
		toast(`Added to the queue: ${result.name}`);
		render();
	});

	const render = () => replace(results, search.results.map(r => {
		const folder = r.type?.id === 'directory';
		const user = r.users?.user?.nicks || '';
		const others = r.users?.count > 1 ? ` and ${r.users.count - 1} more` : '';
		const queued = search.queued.has(r.id);
		return h('div', { class: 'result' },
			h('div', { class: 'info' },
				h('div', { class: 'name' }, folder ? '📁 ' : '', r.name),
				h('div', { class: 'detail' }, [
					formatBytes(r.size),
					`${user}${others}`,
					r.slots ? `${r.slots.str} slots` : null,
					DUPES[r.dupe?.id]
				].filter(Boolean).join(' · ')),
				h('div', { class: 'detail path' }, r.path)),
			h('div', { class: 'actions' },
				// The folder the result is in, in that user's file list.
				api.can('filelists_edit') && r.users?.user ?
					h('button', { type: 'button', onclick: attempt(() => openFileList(r.users.user,
						folder ? r.path : r.path.slice(0, r.path.lastIndexOf('/') + 1) || '/')) }, 'Browse') :
					null,
				api.can('download') ?
					h('button', { type: 'button', disabled: queued, onclick: download(r) }, queued ? 'Queued' : 'Download') :
					null));
	}));

	const refresh = throttle(() => {
		if(closed || search.instance === null) {
			return;
		}

		api.get(`search/${search.instance}/results/0/${MAX_RESULTS}`).then(list => {
			if(closed) {
				return;
			}

			search.results = list;
			if(list.length) {
				setStatus(list.length >= MAX_RESULTS ? `The best ${MAX_RESULTS} results` : `${list.length} result${list.length === 1 ? '' : 's'}`);
			}
			render();
		}).catch(() => {});
	}, 1000);

	const pattern = h('input', { type: 'search', placeholder: 'Search the hubs', 'aria-label': 'Search for', required: true,
		value: search.pattern });
	const type = h('select', { 'aria-label': 'File type' });

	// The server lists the kinds of files; "any" and folders are always there.
	const fillTypes = () => {
		replace(type,
			h('option', { value: 'any' }, 'Any type'),
			(types || []).filter(t => t.id !== 'any' && t.id !== 'directory').map(t => h('option', { value: t.id }, t.str)),
			h('option', { value: 'directory' }, 'Folders'));
		type.value = search.type;
	};
	fillTypes();
	if(!types) {
		api.get('search/types').then(list => {
			types = list;
			fillTypes();
		}).catch(() => {});
	}

	const form = h('form', { class: 'row search-form', onsubmit: attempt(async e => {
		e.preventDefault();
		search.pattern = pattern.value.trim();
		search.type = type.value || 'any';
		if(!search.pattern) {
			return;
		}

		search.results = [];
		search.queued.clear();
		render();
		setStatus('Searching…');
		try {
			const info = await send();
			// The client spaces searches out, so a new one may have to wait.
			if(info.queue_time > 1000) {
				setStatus(`The search is sent in ${Math.ceil(info.queue_time / 1000)} seconds…`);
			}
		} catch(error) {
			setStatus('');
			throw error;
		}
	}) }, pattern, type, h('button', { class: 'primary' }, 'Search'));

	const off = EVENTS.map(name => api.on(name, (data, id) => {
		if(id !== search.instance) {
			return;
		}

		if(name === 'search_hub_searches_sent') {
			if(!search.results.length) {
				setStatus(data.sent ? 'Searching… results appear as they arrive.' : 'The search could not be sent.');
			}
		} else {
			refresh();
		}
	}));

	if(search.instance !== null) {
		listen().then(refresh).catch(() => {
			// It has expired; the next search makes a new one.
			search.instance = null;
		});
	}
	render();
	container.append(h('div', { class: 'page' }, form, status, results));

	return () => {
		closed = true;
		refresh.cancel();
		off.forEach(f => f());
		if(search.instance !== null) {
			api.unlisten(`search/${search.instance}`, EVENTS);
		}
	};
}
