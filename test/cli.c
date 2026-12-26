#include "willflac.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
int main(int argc,char **argv){
    int status;
    if(argc==4&&!strcmp(argv[1],"encode")) status=willflac_encode(argv[2],argv[3]);
    else if(argc==4&&!strcmp(argv[1],"decode")) status=willflac_decode(argv[2],argv[3]);
    else if(argc==5&&!strcmp(argv[1],"decodebounded")) status=willflac_decode_bounded(argv[2],argv[3],strtoull(argv[4],NULL,10));
    else {fprintf(stderr,"usage: %s encode|decode input output | decodebounded input output bytes\n",argv[0]);return 64;}
    if(status)fprintf(stderr,"willflac result: %d\n",status);
    return status;
}
