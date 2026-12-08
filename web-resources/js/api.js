// Copyright (C) 2026 iceman50
// The connection to the web API: one WebSocket carries requests, answers and events.
// A sign-in survives reloads of the tab; with "keep me signed in" it also survives the browser being closed.

const TOKEN = 'dcpp.token';
const REFRESH = 'dcpp.refresh';
const REQUEST_TIMEOUT = 45000;

export class ApiError extends Error {
	constructor(code, message, field) {
		super(message);
		this.code = code;
		this.field = field;
	}
}

class Api {
	constructor() {
		this.socket = null;
		this.pending = new Map();
		this.nextId = 1;
		this.handlers = new Map();
		this.login = null;
		this.onLost = () => {};
	}

	open() {
		return new Promise((resolve, reject) => {
			const scheme = location.protocol === 'https:' ? 'wss' : 'ws';
			const socket = new WebSocket(`${scheme}://${location.host}/api/v1/`);
			let opened = false;

			socket.onopen = () => {
				opened = true;
				this.socket = socket;
				resolve();
			};
			socket.onmessage = e => this.receive(e.data);
			socket.onclose = () => {
				if(!opened) {
					reject(new ApiError(0, 'The server can\'t be reached'));
					return;
				}
				if(this.socket !== socket) {
					return;
				}

				this.socket = null;
				this.failPending();
				if(this.login) {
					this.onLost();
				}
			};
		});
	}

	close() {
		const socket = this.socket;
		this.socket = null;
		this.failPending();
		if(socket) {
			socket.close();
		}
	}

	failPending() {
		for(const p of this.pending.values()) {
			clearTimeout(p.timer);
			p.reject(new ApiError(0, 'The connection was lost'));
		}
		this.pending.clear();
	}

	receive(text) {
		let message;
		try {
			message = JSON.parse(text);
		} catch {
			return;
		}

		if(message.event) {
			for(const f of this.handlers.get(message.event) || []) {
				f(message.data, message.id);
			}
			return;
		}

		const p = this.pending.get(message.callback_id);
		if(!p) {
			return;
		}

		this.pending.delete(message.callback_id);
		clearTimeout(p.timer);
		if(message.code >= 200 && message.code < 300) {
			p.resolve(message.data);
		} else {
			const error = message.error || {};
			p.reject(new ApiError(message.code, error.message || `Request failed (${message.code})`, error.field));
		}
	}

	call(method, path, data) {
		return new Promise((resolve, reject) => {
			if(!this.socket || this.socket.readyState !== WebSocket.OPEN) {
				reject(new ApiError(0, 'Not connected'));
				return;
			}

			const id = this.nextId++;
			const timer = setTimeout(() => {
				this.pending.delete(id);
				reject(new ApiError(0, 'The request timed out'));
			}, REQUEST_TIMEOUT);

			this.pending.set(id, { resolve, reject, timer });
			this.socket.send(JSON.stringify({ callback_id: id, method, path, data }));
		});
	}

	get(path) { return this.call('GET', path); }
	post(path, data) { return this.call('POST', path, data); }
	patch(path, data) { return this.call('PATCH', path, data); }
	remove(path) { return this.call('DELETE', path); }

	// Handlers stay over reconnects; the server's listeners have to be asked for again (see listen).
	on(event, handler) {
		if(!this.handlers.has(event)) {
			this.handlers.set(event, new Set());
		}
		this.handlers.get(event).add(handler);
		return () => this.handlers.get(event).delete(handler);
	}

	listen(module, events) {
		return Promise.all(events.map(e => this.post(`${module}/listeners/${e}`)));
	}

	unlisten(module, events) {
		return Promise.all(events.map(e => this.remove(`${module}/listeners/${e}`).catch(() => {})));
	}

	can(permission) {
		const permissions = this.login?.user?.permissions || [];
		return permissions.includes('admin') || permissions.includes(permission);
	}

	// ---- Signing in ------------------------------------------------------------------------------

	remember(info, keep) {
		this.login = info;
		sessionStorage.setItem(TOKEN, info.auth_token);
		if(info.refresh_token) {
			if(keep) {
				localStorage.setItem(REFRESH, info.refresh_token);
			} else {
				localStorage.removeItem(REFRESH);
			}
		}
	}

	forget() {
		this.login = null;
		sessionStorage.removeItem(TOKEN);
		localStorage.removeItem(REFRESH);
	}

	async signIn(username, password, keep) {
		if(!this.socket) {
			await this.open();
		}

		const info = await this.post('sessions/authorize', { username, password });
		this.remember(info, keep);
	}

	// Sign in again with what was kept; false when there is nothing that still works.
	async resume() {
		const token = sessionStorage.getItem(TOKEN);
		if(!token && !localStorage.getItem(REFRESH)) {
			return false;
		}

		if(!this.socket) {
			await this.open();
		}

		if(token) {
			try {
				this.login = await this.post('sessions/socket', { auth_token: token });
				return true;
			} catch(e) {
				if(!e.code) {
					throw e;
				}
				sessionStorage.removeItem(TOKEN);
			}
		}

		// A refresh token works once; read it just before using it, another tab may have replaced it.
		const refresh = localStorage.getItem(REFRESH);
		if(!refresh) {
			return false;
		}

		try {
			const info = await this.post('sessions/authorize', { grant_type: 'refresh_token', refresh_token: refresh });
			this.remember(info, true);
			return true;
		} catch(e) {
			if(!e.code) {
				throw e;
			}
			if(localStorage.getItem(REFRESH) === refresh) {
				localStorage.removeItem(REFRESH);
			}
			return false;
		}
	}

	async signOut() {
		try {
			await this.remove('sessions/self');
		} catch {
			// The session is dropped here either way.
		}
		this.forget();
		this.close();
	}
}

export const api = new Api();
