#include <stdlib.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <semaphore.h>
#include <time.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <termios.h>

#include "src/marvelmind.h"
static int sem_timedwait_compat(sem_t* s, const struct timespec* abs_timeout){
    for(;;){
        if(sem_trywait(s)==0) return 0;            // pris -> OK
        if(errno != EAGAIN) return -1;             // autre erreur
        struct timespec now; 
        if(clock_gettime(CLOCK_REALTIME, &now)==-1) return -1;
        if( now.tv_sec > abs_timeout->tv_sec ||
           (now.tv_sec == abs_timeout->tv_sec && now.tv_nsec >= abs_timeout->tv_nsec) ){
            errno = ETIMEDOUT;                     // délai dépassé
            return -1;
        }
        struct timespec slp = {0, 5*1000*1000};    // 5 ms
        nanosleep(&slp, NULL);
    }
}
#define sem_timedwait(SEM, TS) sem_timedwait_compat((SEM),(TS))
// ======================== Utilisation ========================
// Compilation (exemple macOS/Linux):
//   gcc -I ./ -o detection detection.c marvelmind_hedge.c -lpthread
// Exécution:
//   ./detection [--port /dev/ttyACM0] [--rate 5]
//   Sous Windows: .\detection.exe [--port COM5] [--rate 5]
// =============================================================

void usage(const char* prog){
    printf("\nUsage: %s [options]\n\n", prog);
    printf("Options:\n");
    printf("  --port <name>   Nom du port série (ex: /dev/ttyACM0, COM5)\n");
    printf("  --rate <Hz>     Fréquence d'attente/rafraîchissement (défaut: 5)\n");
    printf("  -h, --help      Afficher cette aide\n\n");
}

// Flag global d'arrêt (Ctrl+C)
bool terminateProgram=false;


void CtrlHandler(int signum){ 
    terminateProgram = true; 
}

static sem_t *sem;
struct timespec ts;
void semCallback(){ 
    sem_post(sem); 
}



int main(int argc, char** argv){

    int rateHz = 5;              // fréquence d'attente
    int timeoutMs = 1000 / 5;    // dérivé de rateHz

    const char* ttyFileName = DEFAULT_TTY_FILENAME;

    // Parsing simple des arguments
    for(int i=1;i<argc;i++){
        if(strcmp(argv[i],"--help")==0 || strcmp(argv[i],"-h")==0){ usage(argv[0]); return 0; }
        else if(strcmp(argv[i],"--port")==0 && i+1<argc){
            ttyFileName = argv[++i];
        } else if(strcmp(argv[i],"--rate")==0 && i+1<argc){
            rateHz = atoi(argv[++i]);
            if(rateHz<=0) rateHz=5;
        } else {
            fprintf(stderr,"Option inconnue: %s\n", argv[i]);
            usage(argv[0]);
            return 1;
        }
    }
    timeoutMs = 1000 / rateHz;

    // Crée et configure le contexte Marvelmind
    struct MarvelmindHedge* hedge = createMarvelmindHedge();
    if(hedge==NULL){ 
        fprintf(stderr,"Erreur: createMarvelmindHedge()\n"); 
        return 1; }
    hedge->ttyFileName = ttyFileName;  // port série
    hedge->verbose = true;             // logs utiles
    hedge->anyInputPacketCallback = semCallback; // réveil sur paquet

    // Démarre le thread de lecture série
    startMarvelmindHedge(hedge);

    // Handlers Ctrl-C
    signal(SIGINT,  CtrlHandler);
    signal(SIGQUIT, CtrlHandler);
    // Sémaphore POSIX nommé
    sem = sem_open(DATA_INPUT_SEMAPHORE, O_CREAT, 0777, 0);
    if(sem==SEM_FAILED){ 
        perror("sem_open"); 
        sem=NULL; }
    // Boucle principale: attendre un paquet puis afficher la position
    while(!terminateProgram && !hedge->terminationRequired){
        if(clock_gettime(CLOCK_REALTIME, &ts)==-1){ perror("clock_gettime"); break; }
        long add_ns = (long)timeoutMs * 1000000L; // ms -> ns
        ts.tv_nsec += add_ns;
        while(ts.tv_nsec >= 1000000000L){ 
            ts.tv_sec += 1; 
            ts.tv_nsec -= 1000000000L; 
        }
        if(sem_timedwait(sem, &ts)==-1){
            if(errno==ETIMEDOUT){ continue; } // pas de nouveau paquet
        }        // Affiche la position fusionnée si dispo
        printPositionFromMarvelmindHedge(hedge, true);
    }
    // Arrêt et nettoyage
    stopMarvelmindHedge(hedge);
    destroyMarvelmindHedge(hedge);
    if(sem && sem!=SEM_FAILED){ sem_close(sem); 
        sem_unlink(DATA_INPUT_SEMAPHORE); }
    return 0;
}