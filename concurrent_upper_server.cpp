
#include <iostream>
#include <cstring>
#include <cctype>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/types.h>
#include <sys/wait.h>

#define PORT 5555
#define BUFFER_SIZE 1024

int main() {
    int server_fd, client_fd;
    struct sockaddr_in address;
    char buffer[BUFFER_SIZE];
    socklen_t addrlen = sizeof(address);

   
    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket failed");
        return 1;
    }

    
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);

    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        perror("bind failed");
        close(server_fd);
        return 1;
    }

    
    if (listen(server_fd, 5) < 0) {
        perror("listen failed");
        close(server_fd);
        return 1;
    }

    std::cout << "Uppercase server listening on port "
              << PORT << "..." << std::endl;

    
    while (true) {
        
        while (waitpid(-1, NULL, WNOHANG) > 0)
            ;

        addrlen = sizeof(address);
        client_fd = accept(server_fd, (struct sockaddr*)&address, &addrlen);
        if (client_fd < 0) {
            perror("accept failed");
            continue;
        }

        
        pid_t pid = fork();

        if (pid < 0) {
            perror("fork failed");
            close(client_fd);
            continue;
        }

        if (pid == 0) {
           
            close(server_fd);

            char client_ip[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &address.sin_addr,
                      client_ip, INET_ADDRSTRLEN);

            std::cout << "[child " << getpid() << "] serving "
                      << client_ip << ":" << ntohs(address.sin_port)
                      << std::endl;

            
            while (true) {
                ssize_t bytes_read = read(client_fd, buffer, BUFFER_SIZE - 1);
                if (bytes_read <= 0)
                    break;

                buffer[bytes_read] = '\0';

                for (ssize_t i = 0; i < bytes_read; i++)
                    buffer[i] = toupper((unsigned char)buffer[i]);

                write(client_fd, buffer, bytes_read);
            }

            std::cout << "Client " << client_ip
                      << " disconnected." << std::endl;
            close(client_fd);
            return 0;
        } else {
            
            close(client_fd);
           
        }
    }

    close(server_fd);
    return 0;
}
