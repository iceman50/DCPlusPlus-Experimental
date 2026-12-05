/*
 * Copyright (C) 2026 iceman50
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef DCPLUSPLUS_DCPP_HBRI_VALIDATION_H
#define DCPLUSPLUS_DCPP_HBRI_VALIDATION_H

#include <dcpp/core/classes/Exception.h>
#include <dcpp/core/header/typedefs.h>

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

namespace dcpp {

class Socket;

/** Performs the ADC HBRI callback without blocking the hub socket thread. */
class HBRIValidator {
public:
	struct ConnectInfo {
		ConnectInfo(bool aV6, bool aSecure) : v6(aV6), secure(aSecure) { }

		string ip;
		string port;
		string bindAddress;
		bool v6;
		bool secure;
	};

	using MessageCallback = std::function<void(const string&)>;
	/** Called when the hub turned the token down (see Rejected). Returns true when the caller has asked
	the hub for a new challenge, so that the failure isn't reported as final. Runs on the worker thread. */
	using RejectedCallback = std::function<bool()>;

	/** The hub answered the validation request with a token error (STA 150 or 155): it doesn't know the
	token or it has expired, as happens when the challenge reached the client late. Not a verdict on the
	address itself, so a new challenge is worth asking for. */
	class Rejected : public Exception {
	public:
		using Exception::Exception;
	};

	HBRIValidator(const ConnectInfo& connectInfo, const string& request, MessageCallback callback,
		RejectedCallback onRejected = nullptr);
	~HBRIValidator();

	HBRIValidator(const HBRIValidator&) = delete;
	HBRIValidator& operator=(const HBRIValidator&) = delete;

	void stopAndWait() noexcept;

	/** Public for focused protocol tests; throws on peer-controlled invalid input. */
	static void validateConnectInfo(const ConnectInfo& connectInfo);
	static void validateResponse(const string& response);

private:
	class HBRISocket {
	public:
		HBRISocket(bool v6, bool secure, const string& bindAddress, const std::atomic_bool& stopping,
			const MessageCallback& callback);

		bool connect(const string& ip, const string& port);
		void send(const string& data);
		bool readLine(string& data);

	private:
		std::unique_ptr<Socket> socket;
		const bool v6;
		const std::atomic_bool& stopping;
		const MessageCallback& callback;
	};

	static bool runValidation(const ConnectInfo& connectInfo, const string& request,
		const std::atomic_bool& stopping, const MessageCallback& callback);
	static void run(const ConnectInfo& connectInfo, const string& request,
		const std::shared_ptr<std::atomic_bool>& stopping, const MessageCallback& callback,
		const RejectedCallback& onRejected) noexcept;

	std::shared_ptr<std::atomic_bool> stopping;
	std::thread worker;
};

} // namespace dcpp

#endif
