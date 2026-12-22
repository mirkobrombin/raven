/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "ftp.h"

/* The two connections of FTP: the one for commands and their answers, and the one each file or listing comes on. */

static DWORD socket_error(void)
{
	const int error = WSAGetLastError();
	return error == WSAETIMEDOUT ? ERROR_INTERNET_TIMEOUT : error == WSAECONNRESET ? ERROR_INTERNET_CONNECTION_RESET : ERROR_INTERNET_CONNECTION_ABORTED;
}

static void set_timeouts(SOCKET socket, const struct handle *handle)
{
	setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, (const char *)&handle->receive_timeout, sizeof handle->receive_timeout);
	setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, (const char *)&handle->send_timeout, sizeof handle->send_timeout);
}

/* Waits for a socket to be ready: to be written to, or for a connection to come. */
static BOOL wait_socket(SOCKET socket, DWORD timeout, BOOL writing)
{
	struct timeval time = {(long)(timeout / 1000), (long)(timeout % 1000) * 1000};
	fd_set ready, failed;
	FD_ZERO(&ready);
	FD_ZERO(&failed);
	FD_SET(socket, &ready);
	FD_SET(socket, &failed);
	return select(0, writing ? NULL : &ready, writing ? &ready : NULL, &failed, timeout ? &time : NULL) > 0 && !FD_ISSET(socket, &failed);
}

static SOCKET reach(const struct sockaddr *address, int length, const struct handle *handle)
{
	SOCKET made = socket(address->sa_family, SOCK_STREAM, IPPROTO_TCP);
	u_long nonblocking = 1;
	if (made == INVALID_SOCKET)
		return made;
	ioctlsocket(made, FIONBIO, &nonblocking);
	if (connect(made, address, length) && (WSAGetLastError() != WSAEWOULDBLOCK || !wait_socket(made, handle->connect_timeout, TRUE))) {
		closesocket(made);
		return INVALID_SOCKET;
	}
	nonblocking = 0;
	ioctlsocket(made, FIONBIO, &nonblocking);
	set_timeouts(made, handle);
	return made;
}

static DWORD send_all(SOCKET socket, const char *data, DWORD size, DWORD *sent)
{
	while (*sent < size) {
		const int part = send(socket, data + *sent, (int)(size - *sent), 0);
		if (part <= 0)
			return socket_error();
		*sent += part;
	}
	return 0;
}

/* ---- commands ---- */

/* Adds one more line of the server to a text, without the end of the line. */
static DWORD read_line(struct handle *connection, struct bytes *line)
{
	struct ftp *const ftp = connection->ftp;
	for (;;) {
		char part[512];
		int got;
		for (SIZE_T index = 0; index < ftp->received.length; ++index)
			if (ftp->received.data[ftp->received.start + index] == '\n') {
				const BOOL added = add_bytes(line, ftp->received.data + ftp->received.start, index + 1);
				ftp->received.start += index + 1;
				ftp->received.length -= index + 1;
				return added ? 0 : ERROR_NOT_ENOUGH_MEMORY;
			}
		/* No answer has lines like this; what sends them is not an FTP server. */
		if (ftp->received.length > 65536)
			return ERROR_INTERNET_EXTENDED_ERROR;
		got = recv(ftp->control, part, sizeof part, 0);
		if (got <= 0)
			return got ? socket_error() : ERROR_INTERNET_CONNECTION_ABORTED;
		if (!add_bytes(&ftp->received, part, got))
			return ERROR_NOT_ENOUGH_MEMORY;
	}
}

static BOOL is_digit(BYTE character) { return character >= '0' && character <= '9'; }

/* Reads an answer: a line that starts with a number, or all the lines up to one with the same number and a space. */
static DWORD read_answer(struct handle *connection, DWORD *code, char **answer)
{
	struct bytes text = {0};
	const DWORD limit = 1024 * 1024;
	DWORD error;
	*code = 0;
	if (answer)
		*answer = NULL;
	notify(connection, INTERNET_STATUS_RECEIVING_RESPONSE, NULL, 0);
	for (;;) {
		const SIZE_T start = text.length;
		const BYTE *line;
		error = read_line(connection, &text);
		if (error)
			break;
		line = text.data + text.start + start;
		if (text.length - start >= 4 && is_digit(line[0]) && is_digit(line[1]) && is_digit(line[2])) {
			const DWORD number = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');
			if (!start)
				*code = number;
			if (number == *code && line[3] != '-')
				break;
		} else if (!start) {
			error = ERROR_INTERNET_EXTENDED_ERROR;
			break;
		}
		if (text.length > limit) {
			error = ERROR_INTERNET_EXTENDED_ERROR;
			break;
		}
	}
	if (!error) {
		DWORD size = (DWORD)text.length;
		remember_response(*code, (const char *)text.data + text.start, text.length);
		notify(connection, INTERNET_STATUS_RESPONSE_RECEIVED, &size, sizeof size);
		if (answer && (*answer = take(text.length + 1)))
			memcpy(*answer, text.data + text.start, text.length);
	}
	clear_bytes(&text);
	return error;
}

static DWORD send_command(struct handle *connection, const char *verb, const WCHAR *argument)
{
	struct bytes line = {0};
	char *name = argument ? narrow(argument) : NULL;
	DWORD error = 0, sent = 0;
	/* A name with the end of a line in it would be another command. */
	for (const char *at = name; at && *at; ++at)
		if (*at == '\r' || *at == '\n')
			error = ERROR_INVALID_PARAMETER;
	add_bytes(&line, verb, lstrlenA(verb));
	if (name && name[0]) {
		if (verb[0])
			add_bytes(&line, " ", 1);
		add_bytes(&line, name, lstrlenA(name));
	}
	if (!add_bytes(&line, "\r\n", 2))
		error = ERROR_NOT_ENOUGH_MEMORY;
	if (!error) {
		notify(connection, INTERNET_STATUS_SENDING_REQUEST, NULL, 0);
		error = send_all(connection->ftp->control, (const char *)line.data + line.start, (DWORD)line.length, &sent);
		if (!error)
			notify(connection, INTERNET_STATUS_REQUEST_SENT, &sent, sizeof sent);
	}
	give_back(name);
	clear_bytes(&line);
	return error;
}

/* Sends a command and reads its answer; one that refuses is an error, whose text the program can ask for. */
DWORD ftp_command(struct handle *connection, const char *verb, const WCHAR *argument, DWORD *code, char **answer)
{
	DWORD error, number = 0;
	if (answer)
		*answer = NULL;
	if (!connection->ftp)
		return ERROR_INTERNET_INCORRECT_HANDLE_STATE;
	EnterCriticalSection(&connection->ftp->lock);
	if (connection->ftp->transfer)
		error = ERROR_FTP_TRANSFER_IN_PROGRESS;
	else if (!(error = send_command(connection, verb, argument)))
		error = read_answer(connection, &number, answer);
	LeaveCriticalSection(&connection->ftp->lock);
	if (code)
		*code = number;
	return error ? error : number >= 400 ? ERROR_INTERNET_EXTENDED_ERROR : 0;
}

/* Reaches the server and logs in. */
DWORD ftp_connect(struct handle *connection)
{
	const WCHAR *user = connection->user && connection->user[0] ? connection->user : L"anonymous";
	const WCHAR *password = connection->password ? connection->password : connection->user && connection->user[0] ? L"" : L"anonymous@";
	ADDRINFOW hints = {0}, *found = NULL;
	struct text port = {0};
	struct ftp *ftp;
	DWORD error, code = 0;
	ftp = take(sizeof *ftp);
	if (!ftp)
		return ERROR_NOT_ENOUGH_MEMORY;
	InitializeCriticalSection(&ftp->lock);
	ftp->control = INVALID_SOCKET;
	connection->ftp = ftp;
	announce(connection, connection);
	hints.ai_socktype = SOCK_STREAM;
	add_number(&port, connection->port ? connection->port : INTERNET_DEFAULT_FTP_PORT);
	error = GetAddrInfoW(connection->host, port.data, &hints, &found) ? ERROR_INTERNET_NAME_NOT_RESOLVED : 0;
	give_back(port.data);
	if (error)
		return error;
	for (const ADDRINFOW *at = found; at && ftp->control == INVALID_SOCKET && !connection->closed; at = at->ai_next)
		ftp->control = reach(at->ai_addr, (int)at->ai_addrlen, connection);
	FreeAddrInfoW(found);
	if (ftp->control == INVALID_SOCKET)
		return ERROR_INTERNET_CANNOT_CONNECT;
	/* A server that is not ready yet says so first. */
	do
		error = read_answer(connection, &code, NULL);
	while (!error && code < 200);
	if (error)
		return error;
	if (code >= 300)
		return ERROR_INTERNET_EXTENDED_ERROR;
	error = ftp_command(connection, "USER", user, &code, NULL);
	if (!error && code == 331)
		error = ftp_command(connection, "PASS", password, &code, NULL);
	return code == 530 ? ERROR_INTERNET_LOGIN_FAILURE : error;
}

/* ---- transfers ---- */

/* The number after the last of the given signs that has digits behind it. */
static const char *skip_to_digit(const char *text)
{
	while (*text && !is_digit((BYTE)*text))
		++text;
	return text;
}

static DWORD decimal(const char **text)
{
	DWORD value = 0;
	for (; is_digit((BYTE)**text) && value < 1000000; ++*text)
		value = value * 10 + (**text - '0');
	return value;
}

/* Asks the server for a port to connect to. Only the port is taken from the answer: the address is that of the server itself, which behind a
 * translation of addresses is not the one it believes to have, and must not be somebody else's. */
static SOCKET open_passive(struct handle *connection, struct sockaddr_storage *server, int length)
{
	const BOOL extended = server->ss_family == AF_INET6;
	const char *at;
	char *answer = NULL;
	DWORD port = 0, code;
	if (ftp_command(connection, extended ? "EPSV" : "PASV", NULL, &code, &answer) || !answer || code / 100 != 2) {
		give_back(answer);
		return INVALID_SOCKET;
	}
	for (at = answer + 4; *at && *at != '('; ++at)
		;
	at = skip_to_digit(*at ? at : answer + 4);
	if (extended) {
		port = decimal(&at);
	} else {
		DWORD parts[6] = {0};
		for (int index = 0; index < 6; ++index) {
			parts[index] = decimal(&at);
			at = skip_to_digit(at);
		}
		port = (parts[4] & 255) << 8 | (parts[5] & 255);
	}
	give_back(answer);
	if (!port || port > 65535)
		return INVALID_SOCKET;
	if (extended)
		((struct sockaddr_in6 *)server)->sin6_port = htons((u_short)port);
	else
		((struct sockaddr_in *)server)->sin_port = htons((u_short)port);
	return reach((const struct sockaddr *)server, length, connection);
}

/* Waits for the server to connect here, and tells it where. */
static SOCKET open_active(struct handle *connection)
{
	struct sockaddr_storage own;
	int length = sizeof own;
	struct text where = {0};
	SOCKET listener;
	DWORD error;
	if (getsockname(connection->ftp->control, (struct sockaddr *)&own, &length))
		return INVALID_SOCKET;
	((struct sockaddr_in *)&own)->sin_port = 0;
	listener = socket(own.ss_family, SOCK_STREAM, IPPROTO_TCP);
	if (listener == INVALID_SOCKET)
		return listener;
	if (bind(listener, (struct sockaddr *)&own, length) || listen(listener, 1) || getsockname(listener, (struct sockaddr *)&own, &length)) {
		closesocket(listener);
		return INVALID_SOCKET;
	}
	if (own.ss_family == AF_INET6) {
		const DWORD port = ntohs(((struct sockaddr_in6 *)&own)->sin6_port);
		WCHAR address[64] = L"";
		GetNameInfoW((struct sockaddr *)&own, length, address, ARRAYSIZE(address), NULL, 0, NI_NUMERICHOST);
		add_text(&where, L"|2|");
		add_text(&where, address);
		add_text(&where, L"|");
		add_number(&where, port);
		add_text(&where, L"|");
	} else {
		const struct sockaddr_in *const address = (const struct sockaddr_in *)&own;
		const BYTE *const parts = (const BYTE *)&address->sin_addr;
		const DWORD port = ntohs(address->sin_port);
		for (int index = 0; index < 4; ++index) {
			add_number(&where, parts[index]);
			add_text(&where, L",");
		}
		add_number(&where, port >> 8);
		add_text(&where, L",");
		add_number(&where, port & 255);
	}
	error = ftp_command(connection, own.ss_family == AF_INET6 ? "EPRT" : "PORT", where.data, NULL, NULL);
	give_back(where.data);
	if (error) {
		closesocket(listener);
		return INVALID_SOCKET;
	}
	return listener;
}

static void close_data(struct handle *file)
{
	SOCKET data;
	EnterCriticalSection(&file->lock);
	data = file->ftp_file->data;
	file->ftp_file->data = INVALID_SOCKET;
	LeaveCriticalSection(&file->lock);
	if (data != INVALID_SOCKET)
		closesocket(data);
}

/* The size a server gives in brackets when it starts to send: "150 Opening data connection for a.txt (1234 bytes)." */
static void read_size(struct ftp_file *file, const char *answer)
{
	for (; answer && *answer; ++answer)
		if (*answer == '(' && is_digit((BYTE)answer[1])) {
			ULONGLONG size = 0;
			for (++answer; is_digit((BYTE)*answer); ++answer)
				size = size * 10 + (*answer - '0');
			if (*answer == ' ' && (answer[1] == 'b' || answer[1] == 'B')) {
				file->size = size;
				file->has_size = TRUE;
			}
			return;
		}
}

/* Starts a transfer on the connection a new handle was opened on. */
DWORD ftp_open(struct handle *file, const char *verb, const WCHAR *argument, DWORD type, BOOL writing)
{
	struct handle *const connection = file->parent;
	struct sockaddr_storage server;
	int length = sizeof server;
	BOOL active = FALSE;
	SOCKET data;
	char *answer = NULL;
	DWORD error, code = 0;
	if (!connection->ftp)
		return ERROR_INTERNET_INCORRECT_HANDLE_STATE;
	error = ftp_command(connection, (type & FTP_TRANSFER_TYPE_MASK) == FTP_TRANSFER_TYPE_ASCII ? "TYPE A" : "TYPE I", NULL, NULL, NULL);
	if (error)
		return error;
	file->ftp_file = take(sizeof *file->ftp_file);
	if (!file->ftp_file)
		return ERROR_NOT_ENOUGH_MEMORY;
	file->ftp_file->data = INVALID_SOCKET;
	file->ftp_file->writing = writing;
	if (!writing && argument && (type & FTP_TRANSFER_TYPE_MASK) != FTP_TRANSFER_TYPE_ASCII && !lstrcmpA(verb, "RETR") &&
		!ftp_command(connection, "SIZE", argument, &code, &answer) && answer && code == 213) {
		const char *at = skip_to_digit(answer + 3);
		for (; is_digit((BYTE)*at); ++at)
			file->ftp_file->size = file->ftp_file->size * 10 + (*at - '0');
		file->ftp_file->has_size = TRUE;
	}
	give_back(answer);
	if (getpeername(connection->ftp->control, (struct sockaddr *)&server, &length))
		return socket_error();
	data = open_passive(connection, &server, length);
	if (data == INVALID_SOCKET && !(connection->flags & INTERNET_FLAG_PASSIVE)) {
		data = open_active(connection);
		active = TRUE;
	}
	if (data == INVALID_SOCKET)
		return ERROR_INTERNET_CANNOT_CONNECT;
	file->ftp_file->data = data;
	error = ftp_command(connection, verb, argument, &code, &answer);
	if (!error && code / 100 != 1)
		error = ERROR_INTERNET_EXTENDED_ERROR;
	if (!error && active) {
		const SOCKET came = wait_socket(data, connection->connect_timeout, FALSE) ? accept(data, NULL, NULL) : INVALID_SOCKET;
		close_data(file);
		if (came == INVALID_SOCKET)
			error = ERROR_INTERNET_CANNOT_CONNECT;
		else
			set_timeouts(came, file);
		file->ftp_file->data = came;
	}
	if (!error) {
		if (!file->ftp_file->has_size)
			read_size(file->ftp_file, answer);
		connection->ftp->transfer = file;
	} else {
		close_data(file);
	}
	give_back(answer);
	return error;
}

/* Closes a transfer's connection, which ends a file that is sent, and reads what the server says about it. */
DWORD ftp_end(struct handle *file)
{
	struct ftp *const ftp = file->parent->ftp;
	DWORD error = 0, code = 0;
	if (!file->ftp_file || file->ftp_file->ended)
		return 0;
	file->ftp_file->ended = TRUE;
	close_data(file);
	if (!ftp)
		return 0;
	EnterCriticalSection(&ftp->lock);
	if (ftp->transfer == file) {
		error = read_answer(file->parent, &code, NULL);
		ftp->transfer = NULL;
	}
	LeaveCriticalSection(&ftp->lock);
	return error ? error : code >= 400 ? ERROR_INTERNET_EXTENDED_ERROR : 0;
}

/* Ends what another thread waits for on a connection or a transfer. */
void ftp_abort(struct handle *handle)
{
	if (handle->ftp_file && handle->ftp_file->data != INVALID_SOCKET)
		shutdown(handle->ftp_file->data, SD_BOTH);
	if (handle->ftp && handle->ftp->control != INVALID_SOCKET)
		shutdown(handle->ftp->control, SD_RECEIVE);
}

void ftp_release(struct handle *handle)
{
	if (handle->ftp_file) {
		ftp_end(handle);
		give_back(handle->ftp_file);
	}
	if (handle->listing) {
		clear_bytes(&handle->listing->lines);
		give_back(handle->listing->pattern);
		give_back(handle->listing);
	}
	if (handle->ftp) {
		DWORD sent = 0;
		if (handle->ftp->control != INVALID_SOCKET) {
			send_all(handle->ftp->control, "QUIT\r\n", 6, &sent);
			closesocket(handle->ftp->control);
		}
		clear_bytes(&handle->ftp->received);
		DeleteCriticalSection(&handle->ftp->lock);
		give_back(handle->ftp);
	}
	handle->ftp_file = NULL;
	handle->listing = NULL;
	handle->ftp = NULL;
}

/* ---- reading and writing ---- */

DWORD ftp_read(struct handle *file, void *buffer, DWORD size, DWORD *got)
{
	if (!file->ftp_file || file->ftp_file->writing)
		return ERROR_ACCESS_DENIED;
	while (*got < size && !file->ftp_file->ended) {
		const int part = recv(file->ftp_file->data, (char *)buffer + *got, (int)(size - *got), 0);
		if (part > 0) {
			*got += part;
			file->position += part;
			continue;
		}
		if (part < 0)
			return *got ? 0 : file->closed ? ERROR_INTERNET_OPERATION_CANCELLED : socket_error();
		file->complete = TRUE;
		return ftp_end(file);
	}
	return 0;
}

DWORD ftp_write(struct handle *file, const void *buffer, DWORD size, DWORD *put)
{
	if (!file->ftp_file || !file->ftp_file->writing || file->ftp_file->ended)
		return ERROR_ACCESS_DENIED;
	return send_all(file->ftp_file->data, buffer, size, put);
}

DWORD ftp_available(struct handle *file, DWORD *available)
{
	u_long waiting = 0;
	char first;
	if (!file->ftp_file || file->ftp_file->writing)
		return ERROR_ACCESS_DENIED;
	if (file->ftp_file->ended)
		return 0;
	/* Waits until there is something, or the end. */
	if (recv(file->ftp_file->data, &first, 1, MSG_PEEK) < 0)
		return socket_error();
	ioctlsocket(file->ftp_file->data, FIONREAD, &waiting);
	*available = waiting;
	return 0;
}
