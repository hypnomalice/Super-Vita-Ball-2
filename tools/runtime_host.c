#include "runtime_probe.h"
#include "gx_hfr.h"
int main(int argc,char **argv){
    (void)argv;
    if(argc>1){hfr_render(.5f);return 9;}
    return smbita_runtime_probe(stdout);
}
