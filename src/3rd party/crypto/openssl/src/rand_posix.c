#include <errno.h>
#include <sys/random.h>

#include <openssl/crypto.h>
#include <openssl/rand.h>

int RAND_poll(void)
{
    unsigned char entropy[32];
    size_t offset = 0;
    while (offset < sizeof(entropy)) {
        const ssize_t count = getrandom(entropy + offset, sizeof(entropy) - offset, 0);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0) {
            OPENSSL_cleanse(entropy, sizeof(entropy));
            return 0;
        }
        offset += (size_t)count;
    }

    RAND_add(entropy, sizeof(entropy), sizeof(entropy));
    OPENSSL_cleanse(entropy, sizeof(entropy));
    return 1;
}
