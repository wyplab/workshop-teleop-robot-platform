#include "TeleopPreview.h"

int main(int argc,char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    QApplication app(argc,argv);
    const auto args=app.arguments();
    if(args.size()<2 || args.size()>3 || (args.size()==3 && args[2]!="--probe"))return 2;
    return runLocalPreview(args[1],args.size()==3);
}
