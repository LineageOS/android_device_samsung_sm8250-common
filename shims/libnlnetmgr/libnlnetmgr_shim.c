/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "libnlnetmgr_shim"

#include <errno.h>
#include <linux/if_link.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <log/log.h>
#include <net/if.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef IFLA_GSO_MAX_SIZE
#define IFLA_GSO_MAX_SIZE 41
#endif

static int rtnetlink_transact(const void* msg, size_t len) {
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
    if (fd < 0) {
        ALOGE("Failed to open NETLINK_ROUTE socket: %s", strerror(errno));
        return -1;
    }

    struct sockaddr_nl sa;
    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    if (bind(fd, (struct sockaddr*)&sa, sizeof(sa)) < 0) {
        ALOGE("Failed to bind NETLINK_ROUTE socket: %s", strerror(errno));
        close(fd);
        return -1;
    }

    ssize_t sent;
    do {
        sent = sendto(fd, msg, len, 0, NULL, 0);
    } while (sent < 0 && errno == EINTR);

    if (sent < 0 || (size_t)sent != len) {
        ALOGE("Failed to send rtnetlink request: %s", strerror(errno));
        close(fd);
        return -1;
    }

    char resp[4096];
    ssize_t recvd;
    do {
        recvd = recvfrom(fd, resp, sizeof(resp), 0, NULL, NULL);
    } while (recvd < 0 && errno == EINTR);

    close(fd);

    if (recvd < 0) {
        ALOGE("Failed to receive rtnetlink response: %s", strerror(errno));
        return -1;
    }

    size_t remaining = (size_t)recvd;
    for (const struct nlmsghdr* nlh = (const struct nlmsghdr*)resp; NLMSG_OK(nlh, remaining);
         nlh = NLMSG_NEXT(nlh, remaining)) {
        if (nlh->nlmsg_type != NLMSG_ERROR) {
            continue;
        }
        if (nlh->nlmsg_len < NLMSG_LENGTH(sizeof(struct nlmsgerr))) {
            ALOGE("Truncated NLMSG_ERROR response (%u bytes)", nlh->nlmsg_len);
            return -1;
        }
        const struct nlmsgerr* err = (const struct nlmsgerr*)NLMSG_DATA(nlh);
        if (err->error == 0) {
            return 0;
        }
        ALOGE("rtnetlink request rejected: %s (%d)", strerror(-err->error), err->error);
        return -1;
    }

    ALOGE("Missing NLMSG_ERROR ACK in rtnetlink response");
    return -1;
}

int netmgr_rtnetlink_gso_max_size(const char* dev, uint16_t max_size) {
    if (dev == NULL) {
        ALOGE("Interface name is NULL");
        return -1;
    }

    unsigned int ifindex = if_nametoindex(dev);
    if (ifindex == 0) {
        ALOGE("if_nametoindex(%s) failed: %s", dev, strerror(errno));
        return -1;
    }

    struct {
        struct nlmsghdr nlh;
        struct ifinfomsg ifi;
        struct rtattr rta;
        uint32_t gso_max_size;
    } req;

    memset(&req, 0, sizeof(req));
    req.nlh.nlmsg_len = sizeof(req);
    req.nlh.nlmsg_type = RTM_NEWLINK;
    req.nlh.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
    req.ifi.ifi_family = AF_UNSPEC;
    req.ifi.ifi_index = (int)ifindex;
    req.rta.rta_len = RTA_LENGTH(sizeof(req.gso_max_size));
    req.rta.rta_type = IFLA_GSO_MAX_SIZE;
    req.gso_max_size = max_size;

    if (rtnetlink_transact(&req, sizeof(req)) < 0) {
        ALOGE("Failed to set GSO max size %u on %s", max_size, dev);
        return -1;
    }

    ALOGD("Set GSO max size %u on %s", max_size, dev);
    return 0;
}
