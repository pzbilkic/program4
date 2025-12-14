/*
 * registry.c
 *
 * JOIN, PUBLISH, and SEARCH-capable registry framework.
 *
 * JOIN request (from peer):
 *   Byte 0      : Action = 0
 *   Bytes 1�4   : Peer ID (uint32_t, network byte order)
 *
 * PUBLISH request (from peer):
 *   Byte 0      : Action = 1
 *   Bytes 1�.. : Data to be handled in handle_publish()
 *
 * SEARCH request (from peer):
 *   Byte 0      : Action = 2
 *   Bytes 1�.. : Data to be handled in handle_search()
 *
 * Multiple peers are handled via select().
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

/* Networking */
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>

//Constants
#define MAX_PEERS 10 //Only up to 5 peers required, 10 is arbitrary
#define LISTEN_BACKLOG 5 //minimimum number of peers requried by program3

#define ACTION_JOIN 0
#define ACTION_PUBLISH 1
#define ACTION_SEARCH 2

// ********Peer Struct*********
struct peer_entry {
    int active;                 // 1 = slot in use  
    int joined;                 // 1 = JOIN received 

    int sockfd;                 // Connected socket
    uint32_t id;                // Peer ID 
    struct sockaddr_in addr;    // IP + port
};

static struct peer_entry peers[MAX_PEERS]; //global array of all peers

//*** Function Declarations ***//
void handle_join(struct peer_entry *peer);
void handle_publish(struct peer_entry *peer);
void handle_search(struct peer_entry *peer);

int main(int argc, char *argv[]) {
    if (argc != 2) { //if no port number passed
        fprintf(stderr, "Usage: %s <registry_port>\n", argv[0]);
        exit(EXIT_FAILURE);
    }
    int port = atoi(argv[1]); //if port number is outside accepted range
    if (port <= 2000 || port > 65535) {
        fprintf(stderr, "Invalid port number\n");
        exit(EXIT_FAILURE);
    }

    memset(peers, 0, sizeof(peers)); //clear the peer array

    /* Create listening socket */
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0); 
    if (listen_fd < 0) { //error creating socket
        perror("socket");
        exit(EXIT_FAILURE);
    }

    int yes = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)); //Listenign Sockey Descriptor,

    struct sockaddr_in listen_addr; //declared structure to hold IPv4 address and port server will listen on
    memset(&listen_addr, 0, sizeof(listen_addr)); //clears structure just created
    listen_addr.sin_family = AF_INET; //tell system socket will use ipv address
    listen_addr.sin_addr.s_addr = INADDR_ANY; //listen on all network interaces
    listen_addr.sin_port = htons(port); //sets the listening port number
    if (bind(listen_fd, (struct sockaddr *)&listen_addr, sizeof(listen_addr)) < 0) { //bind the socket listen_fd to specific ip address and port
        perror("bind");
        exit(EXIT_FAILURE);
    }
    if (listen(listen_fd, LISTEN_BACKLOG) < 0) { //informs socket to listen for new connections, listen_backlog is max pending connnection queue
        perror("listen");
        exit(EXIT_FAILURE);
    }
    printf("Registry listening on port %d\n", port);

    /* Event loop*/
    while (1) {
        fd_set readfds; //declared file descriptor set
        FD_ZERO(&readfds); //makes readfds empty

        FD_SET(listen_fd, &readfds); //add listening socket to readFds
        int maxfd = listen_fd; //max socket is listening socket descriptor

        /* Add active peer sockets to fd_set */
        for (int i = 0; i < MAX_PEERS; i++) { //loops through peer array
            if (peers[i].active) { //if socket is active
                FD_SET(peers[i].sockfd, &readfds); //add socket to socket set
                if (peers[i].sockfd > maxfd) //update maxFD if required
                    maxfd = peers[i].sockfd;
            }
        }
        // Wait for activity on any socket
        if (select(maxfd + 1, &readfds, NULL, NULL, NULL) < 0) {
            perror("select");
            continue;
        }
        /***** Accept new connections *****/
        if (FD_ISSET(listen_fd, &readfds)) { //check weather listening socket should be read/ is there new connection waiting
            struct sockaddr_in peer_addr; //create a strcut to store the connecting peers IP and port
            socklen_t addrlen = sizeof(peer_addr); 
            int newfd = accept(listen_fd, (struct sockaddr *)&peer_addr, &addrlen); //accepts connection and creates new socket descriptor to commonicuate with peer
            if (newfd >= 0) { //only conitnue if accept worked
                int added = 0; //to track succesful peeer addition / use to idenitfy the registry being full
                for (int i = 0; i < MAX_PEERS; i++) {
                    if (!peers[i].active) {  //if the peer slot is inactive -> if inactive it will be used
                        /***** register new peer in array ******/
                        peers[i].active = 1;
                        peers[i].sockfd = newfd;
                        peers[i].addr = peer_addr;
                        peers[i].joined = 0;
                        peers[i].id = 0;
                        added = 1;
                        printf("New connection from %s\n", inet_ntoa(peer_addr.sin_addr));
                        break;
                    }
                }
                if (!added) { //when registry is full / added = 0 and peer willl not be added
                    fprintf(stderr, "Registry full � rejecting peer\n");
                    close(newfd);
                }
            }
        }

        /* ---------- Handle peer messages ---------- */
        for (int i = 0; i < MAX_PEERS; i++) { //iterate through peer array
            if (!peers[i].active || !FD_ISSET(peers[i].sockfd, &readfds)) //skip if not active peer or if socket isnt ready for reading
                continue; //move to next iteration of loop if cases above exist

            /* Read first byte to determine action */
            uint8_t action; //action variable that will hold first byte of message
            ssize_t n = recv(peers[i].sockfd, &action, 1, MSG_PEEK); //read one byte of data and puts into action variable, n should have #s of bttes read (1)
            if (n <= 0) { //check if recv did not work
                /* Connection closed for error */
                close(peers[i].sockfd);
                memset(&peers[i], 0, sizeof(peers[i]));
                continue;
            }

            /* Call appropriate handler based on action byte */
            switch (action) {
                case ACTION_JOIN:
                    if (!peers[i].joined)
                        handle_join(&peers[i]);
                    else
                        fprintf(stderr, "Duplicate JOIN from peer %u\n", peers[i].id);
                    break;
                case ACTION_PUBLISH:
                    handle_publish(&peers[i]);
                    break;
                case ACTION_SEARCH:
                    handle_search(&peers[i]);
                    break;
                default:
                    fprintf(stderr, "Unknown action %u from peer\n", action);
                    break;
            }
        }
    }

    return 0;
}

void handle_join(struct peer_entry *peer) {
    uint8_t buf[5];
    ssize_t n = recv(peer->sockfd, buf, sizeof(buf), MSG_WAITALL);
    if (n <= 0) {
        close(peer->sockfd);
        memset(peer, 0, sizeof(*peer));
        return;
    }

    if (buf[0] != ACTION_JOIN) {
        fprintf(stderr, "Invalid action for JOIN: %u\n", buf[0]);
        return;
    }

    uint32_t peer_id;
    memcpy(&peer_id, buf + 1, sizeof(peer_id));
    peer_id = ntohl(peer_id);

    peer->id = peer_id;
    peer->joined = 1;

    printf("Peer JOINED:\n  ID : %u\n  IP : %s\n", peer_id,
           inet_ntoa(peer->addr.sin_addr));

    /* Send JOIN response (ACK) */
    uint8_t resp[5];
    resp[0] = 0;
    uint32_t net_id = htonl(peer_id);
    memcpy(resp + 1, &net_id, sizeof(net_id));
    send(peer->sockfd, resp, sizeof(resp), 0);
}

//PUBLISH
void handle_publish(struct peer_entry *peer) {
    /* Placeholder for PUBLISH functionality */
    printf("Received PUBLISH from peer %u (not implemented yet)\n", peer->id);
    // TODO: read full PUBLISH message and store file info 
}

//SEARCH
void handle_search(struct peer_entry *peer) {
    /* Placeholder for SEARCH functionality */
    printf("Received SEARCH from peer %u (not implemented yet)\n", peer->id);
    // TODO: read search query and send back peer info 
}

