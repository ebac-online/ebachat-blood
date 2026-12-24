// The part of libcurl's interface that ../../unix/net.c uses, which ../curl.c does here with the system's own connections: Android
// has a curl inside but gives it to nobody. The numbers of the errors are curl's, since the app tells some of them apart.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <stdlib.h>
#define getentropy(p, n) (arc4random_buf(p, n), 0) // the system's own is there from Android 9 on

typedef void CURL;
typedef struct CURLU CURLU;
typedef int64_t curl_off_t;
typedef int curl_socket_t;
#define CURL_SOCKET_BAD (-1)
typedef enum { CURLSOCKTYPE_IPCXN } curlsocktype;
struct curl_sockaddr { int family, socktype, protocol; unsigned addrlen; struct sockaddr addr; };
struct curl_slist { char *data; struct curl_slist *next; };
typedef enum {
    CURLE_OK = 0, CURLE_UNSUPPORTED_PROTOCOL = 1, CURLE_FAILED_INIT = 2, CURLE_COULDNT_RESOLVE_HOST = 6, CURLE_COULDNT_CONNECT = 7, CURLE_WEIRD_SERVER_REPLY = 8,
    CURLE_REMOTE_ACCESS_DENIED = 9, CURLE_WRITE_ERROR = 23, CURLE_READ_ERROR = 26, CURLE_OUT_OF_MEMORY = 27, CURLE_OPERATION_TIMEDOUT = 28, CURLE_SSL_CONNECT_ERROR = 35,
    CURLE_FILE_COULDNT_READ_FILE = 37, CURLE_ABORTED_BY_CALLBACK = 42, CURLE_SEND_ERROR = 55, CURLE_RECV_ERROR = 56, CURLE_PEER_FAILED_VERIFICATION = 60, CURLE_AGAIN = 81,
} CURLcode;
typedef enum {
    CURLOPT_URL, CURLOPT_USERAGENT, CURLOPT_CUSTOMREQUEST, CURLOPT_HTTPHEADER, CURLOPT_PROXY, CURLOPT_ACCEPT_ENCODING, // pointers
    CURLOPT_READFUNCTION, CURLOPT_READDATA, CURLOPT_SEEKFUNCTION, CURLOPT_SEEKDATA, CURLOPT_HEADERFUNCTION, CURLOPT_HEADERDATA, CURLOPT_WRITEFUNCTION, CURLOPT_WRITEDATA,
    CURLOPT_XFERINFOFUNCTION, CURLOPT_XFERINFODATA, CURLOPT_OPENSOCKETFUNCTION, CURLOPT_OPENSOCKETDATA,
    CURLOPT_LONGS, CURLOPT_NOSIGNAL, CURLOPT_CONNECTTIMEOUT_MS, CURLOPT_SSLVERSION, CURLOPT_TCP_KEEPALIVE, CURLOPT_UPLOAD, CURLOPT_UPLOAD_BUFFERSIZE, CURLOPT_NOBODY, CURLOPT_HTTPGET,
    CURLOPT_HTTP_VERSION, CURLOPT_SUPPRESS_CONNECT_HEADERS, CURLOPT_LOW_SPEED_LIMIT, CURLOPT_LOW_SPEED_TIME, CURLOPT_NOPROGRESS, CURLOPT_CONNECT_ONLY,
    CURLOPT_INFILESIZE_LARGE, // the one curl_off_t
} CURLoption;
typedef enum { CURLINFO_RESPONSE_CODE, CURLINFO_REDIRECT_URL, CURLINFO_ACTIVESOCKET } CURLINFO;
typedef enum { CURLUE_OK, CURLUE_BAD_HANDLE } CURLUcode;
typedef enum { CURLUPART_URL, CURLUPART_SCHEME, CURLUPART_HOST, CURLUPART_PORT, CURLUPART_PATH, CURLUPART_QUERY } CURLUPart;
enum { CURL_GLOBAL_DEFAULT = 3, CURL_SSLVERSION_TLSv1_2 = 6, CURL_HTTP_VERSION_1_1 = 2, CURL_HTTP_VERSION_2TLS = 4, CURLU_DEFAULT_PORT = 1 };
#define CURL_READFUNC_ABORT 0x10000000
#define CURL_SEEKFUNC_OK 0
#define CURL_SEEKFUNC_CANTSEEK 2

CURL *curl_easy_init(void);
void curl_easy_reset(CURL *);
void curl_easy_cleanup(CURL *);
CURLcode curl_easy_setopt(CURL *, CURLoption, ...);
CURLcode curl_easy_perform(CURL *);
CURLcode curl_easy_getinfo(CURL *, CURLINFO, ...);
CURLcode curl_easy_send(CURL *, const void *, size_t, size_t *);
CURLcode curl_easy_recv(CURL *, void *, size_t, size_t *);
struct curl_slist *curl_slist_append(struct curl_slist *, const char *);
void curl_slist_free_all(struct curl_slist *);
CURLcode curl_global_init(long);
CURLU *curl_url(void);
void curl_url_cleanup(CURLU *);
CURLUcode curl_url_set(CURLU *, CURLUPart, const char *, unsigned);
CURLUcode curl_url_get(CURLU *, CURLUPart, char **, unsigned);
void curl_free(void *);
