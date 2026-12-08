// Copyright (C) 2026 iceman50
// Small helpers. Everything that comes from other users is put into the page as text, never as markup.

export function h(tag, props, ...children) {
	const el = document.createElement(tag);
	for(const [key, value] of Object.entries(props || {})) {
		if(value === null || value === undefined || value === false) {
			continue;
		}

		if(key.startsWith('on')) {
			el.addEventListener(key.slice(2), value);
		} else if(key === 'class') {
			el.className = value;
		} else if(key === 'value' || key === 'checked' || key === 'disabled' || key === 'selected') {
			el[key] = value;
		} else {
			el.setAttribute(key, value === true ? '' : value);
		}
	}

	append(el, children);
	return el;
}

export function append(el, children) {
	for(const child of children.flat(Infinity)) {
		if(child !== null && child !== undefined && child !== false) {
			el.append(child instanceof Node ? child : String(child));
		}
	}
	return el;
}

export function replace(el, ...children) {
	el.textContent = '';
	return append(el, children);
}

export function formatBytes(bytes) {
	if(!Number.isFinite(bytes) || bytes < 0) {
		return '';
	}

	const units = ['B', 'KiB', 'MiB', 'GiB', 'TiB', 'PiB'];
	let i = 0;
	while(bytes >= 1024 && i < units.length - 1) {
		bytes /= 1024;
		++i;
	}
	return `${i ? bytes.toFixed(bytes < 10 ? 2 : 1) : bytes} ${units[i]}`;
}

export const formatSpeed = bytes => `${formatBytes(bytes || 0)}/s`;

export function formatDuration(seconds) {
	if(!(seconds > 0)) {
		return '';
	}
	const minutes = Math.floor(seconds / 60);
	if(minutes >= 60) {
		return `${Math.floor(minutes / 60)} h ${minutes % 60} min left`;
	}
	return minutes ? `${minutes} min left` : `${seconds} s left`;
}

// A control with its name above it.
export const field = (text, control) => h('label', { class: 'field' }, text, control);

export function formatTime(seconds) {
	const date = new Date(seconds * 1000);
	const time = date.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
	return date.toDateString() === new Date().toDateString() ? time : `${date.toLocaleDateString()} ${time}`;
}

// Web addresses become links; anything else, magnet and hub addresses included, stays text.
export function linkify(text) {
	const parts = [];
	const pattern = /\bhttps?:\/\/[^\s<>"]+/gi;
	let last = 0;
	for(const match of text.matchAll(pattern)) {
		const url = match[0].replace(/[.,;:!?)\]}']+$/, '');
		if(url.length <= 8) {
			continue;
		}

		parts.push(text.slice(last, match.index));
		parts.push(h('a', { href: url, target: '_blank', rel: 'noopener noreferrer' }, url));
		last = match.index + url.length;
	}
	parts.push(text.slice(last));
	return parts;
}

let toastTimer;

export function toast(message) {
	const el = document.getElementById('toast');
	el.textContent = message;
	el.hidden = false;
	clearTimeout(toastTimer);
	toastTimer = setTimeout(() => { el.hidden = true; }, 5000);
}

// For buttons and forms: show what went wrong instead of failing quietly.
export const attempt = action => async (...args) => {
	try {
		await action(...args);
	} catch(e) {
		toast(e.message);
	}
};

// Run at most once per interval, and always once after the last call.
export function throttle(action, interval) {
	let timer = null;
	let again = false;
	const run = () => {
		action();
		timer = setTimeout(() => {
			timer = null;
			if(again) {
				again = false;
				run();
			}
		}, interval);
	};
	const call = () => {
		if(timer) {
			again = true;
		} else {
			run();
		}
	};
	call.cancel = () => {
		clearTimeout(timer);
		timer = null;
		again = false;
	};
	return call;
}
