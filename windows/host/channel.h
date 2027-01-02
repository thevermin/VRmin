#pragma once
#include "host.h"
#include "red.h"
#include <mbedtls/ssl.h>
#include <memory>

// SOCKET is pointer-sized on Win64. Readers and writers keep the channel
// alive until both have finished, including while a new Quest reconnects.
class QuestChannel {
    mbedtls_ssl_context ssl;
    std::mutex lock;
    static int transmit(void *ctx, const unsigned char *p, size_t n) {
        int count = send(static_cast<QuestChannel*>(ctx)->socket, (const char*)p, (int)n, 0);
        return count < 0 && WSAGetLastError() == WSAEWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_WRITE : count;
    }
    static int receive(void *ctx, unsigned char *p, size_t n) {
        int count = recv(static_cast<QuestChannel*>(ctx)->socket, (char*)p, (int)n, 0);
        return count < 0 && WSAGetLastError() == WSAEWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_READ : count;
    }
    bool wait(int r, ULONGLONG until) {
        if (r != MBEDTLS_ERR_SSL_WANT_WRITE && r != MBEDTLS_ERR_SSL_WANT_READ) return false;
        auto now = GetTickCount64();
        if (until && now >= until) return false;
        WSAPOLLFD p{socket, (SHORT)(r == MBEDTLS_ERR_SSL_WANT_WRITE ? POLLWRNORM : POLLRDNORM), 0};
        return WSAPoll(&p, 1, until ? int(until-now) : -1) > 0 && !(p.revents & (POLLERR|POLLNVAL));
    }
public:
    const SOCKET socket;
    explicit QuestChannel(SOCKET fd): socket(fd) { mbedtls_ssl_init(&ssl); }
    ~QuestChannel() { mbedtls_ssl_free(&ssl); closesocket(socket); }
    bool acceptTLS() {
        u_long on = 1;
        auto config = red_config_servidor();
        if (!config || ioctlsocket(socket,FIONBIO,&on) || mbedtls_ssl_setup(&ssl,config)) return false;
        mbedtls_ssl_set_bio(&ssl,this,transmit,receive,nullptr);
        auto until = GetTickCount64()+5000;
        for (;;) {
            int r = mbedtls_ssl_handshake(&ssl);
            if (!r) return true;
            if (!wait(r,until)) return false;
        }
    }
    bool transfer(bool writing, void *data, size_t size, int timeout) {
        auto until = timeout ? GetTickCount64()+timeout : 0;
        auto p = static_cast<unsigned char*>(data);
        while (size) {
            int r;
            {
                std::lock_guard<std::mutex> guard(lock);
                r = writing ? mbedtls_ssl_write(&ssl,p,size) : mbedtls_ssl_read(&ssl,p,size);
            }
            if (r > 0) { p += r; size -= r; }
            else if (!wait(r,until)) return false;
        }
        return true;
    }
};
using Channel = std::shared_ptr<QuestChannel>;
inline bool sendAll(const Channel &c,const void *p,size_t n) { return c->transfer(true,const_cast<void*>(p),n,5000); }
inline bool readExact(const Channel &c,void *p,size_t n,int timeout=0) { return c->transfer(false,p,n,timeout); }
