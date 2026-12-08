// Copyright (C) 2026 iceman50
// The page: signing in, the frame around the views, and moving between them.

import { api } from './api.js';
import { h, replace, formatSpeed, attempt, toast } from './dom.js';
import { store, watch, load, unreadOf } from './store.js';
import { hubsView } from './hubs.js';
import { messagesView } from './messages.js';
import { searchView, resetSearch } from './search.js';
import { queueView } from './queue.js';
import { filesView } from './files.js';
import { transfersView } from './transfers.js';
import { shareView } from './share.js';
import { favoritesView } from './favorites.js';
import { settingsView } from './settings.js';
import { accountsView } from './accounts.js';

// The "extra" pages are behind "More" on a narrow screen.
const VIEWS = {
	hubs: { title: 'Hubs', permission: 'hubs_view', mount: hubsView },
	messages: { title: 'Messages', permission: 'private_chat_view', mount: messagesView },
	search: { title: 'Search', permission: 'search', mount: searchView },
	queue: { title: 'Queue', permission: 'queue_view', mount: queueView },
	files: { title: 'File lists', permission: 'filelists_view', mount: filesView, extra: true },
	transfers: { title: 'Transfers', permission: 'transfers', mount: transfersView, extra: true },
	share: { title: 'Share', permission: 'share_view', mount: shareView, extra: true },
	favorites: { title: 'Favorites', permission: 'favorite_hubs_view', mount: favoritesView, extra: true },
	settings: { title: 'Settings', permission: 'settings_view', mount: settingsView, extra: true },
	accounts: { title: 'Accounts', permission: 'admin', mount: accountsView, extra: true }
};

const root = document.getElementById('app');
let leaveView = null;
let shell = null;
let reconnecting = null;

const allowed = () => Object.keys(VIEWS).filter(name => api.can(VIEWS[name].permission));

function moreView(container) {
	container.append(h('div', { class: 'page' },
		h('div', { class: 'row toolbar' }, h('h2', {}, 'More')),
		h('div', { class: 'items' }, allowed().filter(name => VIEWS[name].extra).map(name =>
			h('a', { class: 'item', href: `#/${name}` }, h('span', { class: 'name' }, VIEWS[name].title))))));
}

function leave() {
	leaveView?.();
	leaveView = null;
}

function route() {
	if(!shell) {
		return;
	}

	const [name, arg] = location.hash.replace(/^#\//, '').split('/');
	const names = allowed();
	const more = name === 'more' && names.some(n => VIEWS[n].extra);
	const current = more ? 'more' : names.includes(name) ? name : names[0];

	leave();
	replace(shell.main);
	for(const [key, link] of Object.entries(shell.links)) {
		link.element.classList.toggle('selected', key === current);
	}
	shell.more?.classList.toggle('selected', more || !!VIEWS[current]?.extra);

	if(!current) {
		shell.main.append(h('p', { class: 'empty' }, 'This account has no rights to anything this page shows.'));
		return;
	}
	leaveView = (more ? moreView : VIEWS[current].mount)(shell.main, arg) || null;
}

function updateFrame() {
	if(!shell) {
		return;
	}

	const sum = map => [...map.values()].reduce((n, item) => n + unreadOf(item), 0);
	const unread = { hubs: sum(store.hubs), messages: sum(store.chats) };

	for(const [name, link] of Object.entries(shell.links)) {
		link.badge.textContent = unread[name] || '';
		link.badge.hidden = !unread[name];
	}

	replace(shell.speeds, store.stats.speed_down === undefined ? null :
		[h('span', {}, `↓ ${formatSpeed(store.stats.speed_down)}`), h('span', {}, `↑ ${formatSpeed(store.stats.speed_up)}`)]);
	shell.away.textContent = store.away ? 'Away' : 'Here';
	shell.away.setAttribute('aria-pressed', String(store.away));
	document.title = `${unread.messages ? `(${unread.messages}) ` : ''}DC++ Experimental`;
}

function showShell() {
	const links = {};
	const nav = h('nav', { 'aria-label': 'Main' }, allowed().map(name => {
		const badge = h('span', { class: 'badge', hidden: true });
		const element = h('a', { href: `#/${name}`, class: VIEWS[name].extra ? 'extra' : null }, VIEWS[name].title, badge);
		links[name] = { element, badge };
		return element;
	}));
	const more = allowed().some(name => VIEWS[name].extra) ? h('a', { href: '#/more', class: 'more' }, 'More') : null;
	if(more) {
		nav.append(more);
	}

	const speeds = h('span', { class: 'speeds' });
	const away = h('button', { type: 'button', title: 'Away mode', onclick: attempt(async () => {
		const state = await api.post('system/away', { away: !store.away });
		store.away = state.id !== 'off';
		updateFrame();
	}) });
	const banner = h('div', { class: 'banner', role: 'alert', hidden: true }, 'The connection was lost. Reconnecting…');
	const main = h('main', {});

	replace(root, h('div', { class: 'shell' },
		h('header', { class: 'top' },
			h('strong', { class: 'brand' }, 'DC++ Experimental'),
			speeds,
			away,
			h('button', { type: 'button', onclick: async () => {
				await api.signOut();
				showLogin();
			} }, 'Sign out')),
		banner,
		nav,
		main));

	shell = { main, links, more, speeds, away, banner };
	updateFrame();
	route();
}

function closeShell() {
	leave();
	shell = null;
	clearTimeout(reconnecting);
	reconnecting = null;
	resetSearch();
	document.title = 'DC++ Experimental';
}

function showLogin(message) {
	closeShell();

	const username = h('input', { type: 'text', autocomplete: 'username', autocapitalize: 'off', spellcheck: 'false', required: true });
	const password = h('input', { type: 'password', autocomplete: 'current-password', required: true });
	const keep = h('input', { type: 'checkbox' });
	const error = h('p', { class: 'error', role: 'alert' }, message || '');
	const button = h('button', { class: 'primary' }, 'Sign in');

	replace(root, h('form', { class: 'login', onsubmit: async e => {
		e.preventDefault();
		button.disabled = true;
		error.textContent = '';
		try {
			// A socket that sat on this page may have been closed by the server.
			api.close();
			await api.signIn(username.value, password.value, keep.checked);
			await start();
		} catch(failure) {
			error.textContent = failure.message;
			button.disabled = false;
		}
	} },
		h('h1', {}, 'DC++ Experimental'),
		h('label', {}, 'Username', username),
		h('label', {}, 'Password', password),
		h('label', { class: 'check' }, keep, 'Keep me signed in on this device'),
		button,
		error));
	username.focus();
}

async function start() {
	await load();
	showShell();
}

// The socket went away: sign in again with what was kept, waiting longer after each failure.
function reconnect(delay) {
	reconnecting = setTimeout(async () => {
		try {
			api.close();
			if(!await api.resume()) {
				api.forget();
				showLogin('You have been signed out.');
				return;
			}

			await load();
			if(!shell) {
				return;
			}
			reconnecting = null;
			shell.banner.hidden = true;
			updateFrame();
			route();
		} catch {
			if(shell) {
				reconnect(Math.min(delay * 2, 15000));
			}
		}
	}, delay);
}

api.onLost = () => {
	if(shell && !reconnecting) {
		shell.banner.hidden = false;
		reconnect(1000);
	}
};

watch(updateFrame);
window.addEventListener('hashchange', route);

(async () => {
	try {
		if(await api.resume()) {
			await start();
			return;
		}
		showLogin();
	} catch(e) {
		toast(e.message);
		showLogin(e.message);
	}
})();
