#include "WorkshopRenderer.h"
#include "WorkshopWorld.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glu.h>
#include <opencv2/imgproc.hpp>
extern "C" {
#include <libavutil/frame.h>
}
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
using W = WorkshopWorld;
constexpr double pi = 3.141592653589793;
constexpr double deg = 180.0 / pi;

struct Color { unsigned char r, g, b; };
const Color steel{103,121,127}, pale{198,205,196}, dark{54,67,70}, yellow{225,169,47};
void paint(Color c) { glColor3ub(c.r,c.g,c.b); }

void face(double x0,double y0,double x1,double y1,double z) {
    glNormal3f(0,0,1);
    glVertex3d(x0,y0,z); glVertex3d(x1,y0,z); glVertex3d(x1,y1,z); glVertex3d(x0,y1,z);
}

void box(double x,double y,double z,double w,double d,double h, Color c) {
    paint(c);
    glPushMatrix(); glTranslated(x,y,z); glScaled(w,d,h);
    glBegin(GL_QUADS);
    face(-.5,-.5,.5,.5,1);
    glNormal3f(0,0,-1);
    glVertex3f(-.5,-.5,0); glVertex3f(-.5,.5,0); glVertex3f(.5,.5,0); glVertex3f(.5,-.5,0);
    const float corners[4][2]={{-.5,-.5},{.5,-.5},{.5,.5},{-.5,.5}};
    for(int i=0;i<4;++i) {
        const auto& a=corners[i]; const auto& b=corners[(i+1)%4];
        glNormal3f(b[1]-a[1],a[0]-b[0],0);
        glVertex3f(a[0],a[1],0); glVertex3f(b[0],b[1],0);
        glVertex3f(b[0],b[1],1); glVertex3f(a[0],a[1],1);
    }
    glEnd(); glPopMatrix();
}

void cylinder(double x,double y,double z,double r,double top,double h,Color c, int n=32) {
    paint(c); glBegin(GL_QUAD_STRIP);
    for(int i=0;i<=n;++i) {
        double a=i*2*pi/n, dx=std::cos(a),dy=std::sin(a);
        glNormal3d(dx,dy,(r-top)/h);
        glVertex3d(x+r*dx,y+r*dy,z); glVertex3d(x+top*dx,y+top*dy,z+h);
    }
    glEnd(); glBegin(GL_TRIANGLE_FAN); glNormal3f(0,0,1); glVertex3d(x,y,z+h);
    for(int i=0;i<=n;++i) {
        double a=i*2*pi/n; glVertex3d(x+top*std::cos(a),y+top*std::sin(a),z+h);
    }
    glEnd();
}

void pipe(double x,double y,double z,double dx,double dy,double dz,double r,Color c) {
    double length=std::sqrt(dx*dx+dy*dy+dz*dz);
    glPushMatrix(); glTranslated(x,y,z);
    if(dx!=0 || dy!=0) glRotated(std::acos(dz/length)*deg,-dy,dx,0);
    cylinder(0,0,0,r,r,length,c,12);
    glPopMatrix();
}

GLuint texture(const cv::Mat& bgr,bool repeat=false) {
    GLuint id; glGenTextures(1,&id); glBindTexture(GL_TEXTURE_2D,id);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,repeat?GL_REPEAT:GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,repeat?GL_REPEAT:GL_CLAMP_TO_EDGE);
    gluBuild2DMipmaps(GL_TEXTURE_2D,GL_RGB,bgr.cols,bgr.rows,GL_BGR,GL_UNSIGNED_BYTE,bgr.data);
    return id;
}

GLuint signTexture(const char* title,const char* subtitle,cv::Scalar band) {
    cv::Mat img(128,512,CV_8UC3,cv::Scalar(53,57,52));
    cv::rectangle(img,{3,3},{508,124},{187,196,188},2);
    cv::rectangle(img,{8,9},{19,118},band,-1);
    cv::putText(img,title,{32,69},cv::FONT_HERSHEY_DUPLEX,1.68,{234,240,234},3,cv::LINE_AA);
    cv::putText(img,subtitle,{36,105},cv::FONT_HERSHEY_SIMPLEX,.70,band,2,cv::LINE_AA);
    for(int x:{9,500}) for(int y:{8,119}) cv::circle(img,{x,y},2,{131,137,133},-1);
    return texture(img);
}

// Sign faces the camera on the side from which its text is readable.
void sign(GLuint tex,double x,double y,double z,double rx,double ry,double width,double height) {
    double dx=rx*width*.5,dy=ry*width*.5;
    glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D,tex);
    glColor3f(1,1,1); glBegin(GL_QUADS); glNormal3d(ry,-rx,0);
    glTexCoord2f(0,1); glVertex3d(x-dx,y-dy,z);
    glTexCoord2f(1,1); glVertex3d(x+dx,y+dy,z);
    glTexCoord2f(1,0); glVertex3d(x+dx,y+dy,z+height);
    glTexCoord2f(0,0); glVertex3d(x-dx,y-dy,z+height);
    glEnd(); glDisable(GL_TEXTURE_2D);
}

// Bake ambient shadows and bands of daylight in world space once for the fixed workshop.
GLuint concrete(const W& world) {
    const int side=1024;
    const double scale=side/W::kWorldSize;
    cv::Mat shadowMask(side,side,CV_8U,cv::Scalar(0));
    auto point=[&](double x,double y) { return cv::Point(cvRound(x*scale),cvRound(y*scale)); };
    for(int y=0;y<W::kGridSize;++y) for(int x=0;x<W::kGridSize;++x) {
        if(!world.IsSolidCell(x,y)) continue;
        double sx=x*W::kCellSize, sy=y*W::kCellSize;
        cv::rectangle(shadowMask,point(sx-.2,sy-.15),point(sx+1.92,sy+1.8),cv::Scalar(63),-1);
    }
    for(const auto& p:world.Props()) if(p.solid) {
        auto at=point(p.x,p.y);
        auto end=point(p.x+p.height*.42,p.y+p.height*.19);
        cv::line(shadowMask,at,end,cv::Scalar(54),std::max(2,cvRound(p.radius*scale*1.9)));
    }
    cv::GaussianBlur(shadowMask,shadowMask,{0,0},5);
    cv::Mat grain(side,side,CV_8UC3);
    cv::RNG rng(37);
    for(int y=0;y<side;++y) for(int x=0;x<side;++x) {
        double wx=x/scale, wy=y/scale;
        double sun=std::exp(-std::pow((wy-13.2)/5.8,2));
        double phase=std::fmod(wx+.39*wy,3.7);
        double light=24*sun*std::min(1.0,std::max(0.0,(1.40-std::abs(phase-1.7))*5));
        int shade=cvRound(light+4*std::sin(wx*2.2)*std::cos(wy*1.7))-shadowMask.at<uchar>(y,x)+rng.uniform(-9,10);
        if(std::fmod(wx,3)<.025 || std::fmod(wy,3)<.025) shade-=25;
        grain.at<cv::Vec3b>(y,x)={uchar(142+shade),uchar(149+shade),uchar(148+shade)};
    }
    return texture(grain);
}

void floorAndRoof(GLuint floor) {
    glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D,floor); glColor3f(1,1,1);
    glBegin(GL_QUADS); glNormal3f(0,0,1);
    glTexCoord2i(0,0); glVertex3f(0,0,0); glTexCoord2i(1,0); glVertex3f(24,0,0);
    glTexCoord2i(1,1); glVertex3f(24,24,0); glTexCoord2i(0,1); glVertex3f(0,24,0);
    glEnd(); glDisable(GL_TEXTURE_2D);
    // Aisle edge paint and interruptions at the four-way junction.
    for(double y:{12.05,14.95}) for(double x:{5.95,18.05})
        box(x,y,.003,8.8,.075,.003,yellow);
    for(double x:{10.55,13.45}) {
        box(x,6.7,.003,.075,10.4,.003,yellow);
        box(x,18.75,.003,.075,7.4,.003,yellow);
    }
    for(double x=3.5;x<22;x+=3) {
        paint({207,208,186}); glBegin(GL_TRIANGLES); glNormal3f(0,0,1);
        glVertex3d(x+.30,13.5,.009); glVertex3d(x-.20,13.29,.009); glVertex3d(x-.20,13.71,.009); glEnd();
    }
    box(12,12,4.64,23,23,.14,{175,186,182});
    for(double y=1.6;y<23;y+=.64) box(12,y,4.59,22,.04,.06,{122,139,142});
    for(double x=2;x<23;x+=3.7) {
        box(x,12,4.11,.18,22,.10,steel);
        box(x,12,4.19,.07,22,.35,steel);
        for(double y=2.5;y<22;y+=2.0) {
            pipe(x,y,4.20,0,1,.34,.028,dark); pipe(x,y+1,4.54,0,1,-.34,.028,dark);
        }
        for(double y:{6.0,13.5,19.5}) {
            box(x,y,4.02,.29,1.55,.08,dark);
            glDisable(GL_LIGHTING); box(x,y,4.00,.25,1.49,.025,{252,245,213}); glEnable(GL_LIGHTING);
        }
    }
}

void structure(const W& world) {
    for(int y=0;y<W::kGridSize;++y) for(int x=0;x<W::kGridSize;++x) {
        auto cell=world.CellAt(x,y);
        if(!W::IsWallCell(cell)) continue;
        double cx=(x+.5)*1.5,cy=(y+.5)*1.5;
        bool pillar=cell==W::CELL_PILLAR, door=cell==W::CELL_WALL_DOOR;
        if(pillar) {
            // Broad concrete plinth with a narrower steel I-section above it.
            box(cx,cy,0,1.50,1.50,.13,{120,128,124});
            box(cx,cy,.13,.84,.84,.82,{179,149,68});
            for(double z:{.25,.58}) box(cx,cy,z,.85,.85,.12,dark);
            box(cx,cy,.95,.91,.91,.07,steel);
            box(cx,cy,1.02,.14,.57,3.55,{100,121,124});
            for(double dy:{-.28,.28}) box(cx,cy+dy,1.02,.64,.08,3.55,steel);
            box(cx,cy,4.05,.75,.73,.12,steel);
            for(double dx:{-.29,.29}) for(double dy:{-.30,.30})
                cylinder(cx+dx,cy+dy,1.02,.035,.035,.024,dark,6);
        } else {
            box(cx,cy,0,1.50,1.50,4.60,{178,185,176});
            box(cx,cy,0,1.51,1.51,1.01,{102,127,123});
            box(cx,cy,1.02,1.514,1.514,.04,{208,194,143});
        }
        if(door) {
            box(cx,cy,.04,1.525,1.525,3.0,{125,142,144});
            for(double z=.12;z<3.0;z+=.18) box(cx,cy,z,1.53,1.53,.027,steel);
        } else if(cell==W::CELL_WALL_PANEL) {
            box(cx,cy,.7,1.58,1.58,1.12,{122,147,147});
            box(cx,cy,1.53,1.59,1.59,.16,{66,90,94});
        }
    }
    // Clerestory glazing sits above the pipe runs on the north and south walls.
    for(double side:{1.52,22.48}) for(double x=2.4;x<22;x+=2.5) {
        box(x,side,3.79,2.12,.07,.68,dark);
        glDisable(GL_LIGHTING);
        box(x,side,3.84,2.0,.08,.55,{191,214,218});
        glEnable(GL_LIGHTING);
        for(double dx:{-.50,0.0,.50}) box(x+dx,side,3.82,.036,.095,.60,steel);
    }
    for(int i=0;i<3;++i) {
        Color c=i==0?Color{162,92,56}:i==1?Color{114,150,146}:Color{156,157,142};
        double z=3.23+i*.22;
        for(double side:{1.63,22.37}) {
            pipe(1.55,side,z,20.9,0,0,.078,c); pipe(side,1.55,z,0,20.9,0,.078,c);
            for(double p=2;p<22;p+=2.3) {
                pipe(p,side,z,.07,0,0,.099,steel); pipe(side,p,z,0,.07,0,.099,steel);
            }
        }
    }
}

void shadow(const W::Prop& p) {
    if(!p.solid) return;
    glDisable(GL_LIGHTING); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE); glBegin(GL_TRIANGLE_FAN);
    glColor4f(.10,.14,.16,.48); glVertex3f(p.x,p.y,.014f);
    for(int i=0;i<=24;++i) {
        double a=i*2*pi/24;
        glColor4f(.10,.14,.16,0); glVertex3d(p.x+.12+p.radius*1.7*std::cos(a),p.y+.08+p.radius*1.5*std::sin(a),.014);
    }
    glEnd(); glDepthMask(GL_TRUE); glDisable(GL_BLEND); glEnable(GL_LIGHTING);
}

void equipment(const W::Prop& p) {
    double x=p.x,y=p.y,r=p.radius,h=p.height;
    switch(p.type) {
    case W::PROP_TANK: case W::PROP_REACTOR: {
        Color metal=p.type==W::PROP_TANK?Color{183,198,198}:Color{152,174,181};
        cylinder(x,y,0,r*1.09,r*1.09,.12,dark);
        const GLfloat spec[]={.72f,.76f,.76f,1}, off[]={0,0,0,1};
        glMaterialfv(GL_FRONT_AND_BACK,GL_SPECULAR,spec); glMaterialf(GL_FRONT_AND_BACK,GL_SHININESS,35);
        cylinder(x,y,.12,r,r,h-.40,metal);
        cylinder(x,y,h-.28,r,r*.88,.10,metal);
        cylinder(x,y,h-.18,r*.88,r*.54,.10,metal);
        cylinder(x,y,h-.10,r*.55,r*.23,.11,metal);
        for(double z:{.22,h*.46,h-.29}) cylinder(x,y,z,r+.012,r+.012,.035,steel);
        glMaterialfv(GL_FRONT_AND_BACK,GL_SPECULAR,off);
        for(double dy:{-.15,.15}) pipe(x-r-.055,y+dy,.18,0,0,h-.1,.024,dark);
        for(double z=.32;z<h;z+=.26) pipe(x-r-.07,y-.15,z,0,.30,0,.019,steel);
        pipe(x,y,h,0,0,.32,.076,steel); pipe(x,y,h+.32,.62,0,0,.076,steel);
        break;
    }
    case W::PROP_CRATE:
        box(x,y,0,r*2,r*2,h,{144,115,77});
        for(double o:{-.74,.74}) box(x+r*o,y,.06,r*.17,r*2.03,h-.035,dark);
        box(x,y,h-.09,r*2.05,r*2.05,.085,{173,145,104}); break;
    case W::PROP_CONE:
        box(x,y,.01,r*2,r*2,.045,dark);
        cylinder(x,y,.05,r*.84,r*.11,h-.05,{219,96,39});
        cylinder(x,y,h*.49,r*.55,r*.43,h*.14,{239,232,204}); break;
    case W::PROP_BOLLARD:
        cylinder(x,y,0,r*1.35,r*1.35,.08,steel); cylinder(x,y,.08,r,r,h-.08,yellow);
        for(double z:{.33,.58}) cylinder(x,y,z,r+.003,r+.003,.12,dark);
        break;
    case W::PROP_BEACON_RED: case W::PROP_BEACON_AMBER:
        cylinder(x,y,0,r,r,.12,steel); cylinder(x,y,.12,r*.41,r*.41,h-.33,dark);
        cylinder(x,y,h-.21,r,r,.19,p.type==W::PROP_BEACON_RED?Color{230,63,46}:yellow); break;
    case W::PROP_STEAM: break;
    default: {
        Color c=p.type==W::PROP_DRUM_RED?Color{180,79,59}:p.type==W::PROP_DRUM_BLUE?Color{63,116,145}:yellow;
        cylinder(x,y,.018,r,r,h,c);
        for(double z:{.02,h*.31,h*.67,h-.025}) cylinder(x,y,z,r+.011,r+.011,.025,steel);
        cylinder(x-.09,y+.07,h+.018,.043,.043,.012,dark);
        box(x-r,y,h*.4,.012,r*.75,h*.19,{224,220,194}); break;
    }}
}

struct Offscreen {
    EGLDisplay display=EGL_NO_DISPLAY;
    EGLSurface surface=EGL_NO_SURFACE;
    EGLContext context=EGL_NO_CONTEXT;
    void open(int width,int height) {
        display=eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,nullptr);
        if(display==EGL_NO_DISPLAY || !eglInitialize(display,nullptr,nullptr) || !eglBindAPI(EGL_OPENGL_API))
            throw std::runtime_error("cannot initialize headless Mesa EGL");
        const EGLint attributes[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,
            EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_DEPTH_SIZE,24,EGL_NONE};
        EGLConfig config; EGLint count=0;
        if (!eglChooseConfig(display,attributes,&config,1,&count) || !count)
            throw std::runtime_error("no EGL color/depth configuration");
        const EGLint size[]={EGL_WIDTH,width,EGL_HEIGHT,height,EGL_NONE};
        surface=eglCreatePbufferSurface(display,config,size);
        context=eglCreateContext(display,config,EGL_NO_CONTEXT,nullptr);
        if(surface==EGL_NO_SURFACE || context==EGL_NO_CONTEXT || !eglMakeCurrent(display,surface,surface,context))
            throw std::runtime_error("cannot make simulation camera context current");
    }
    ~Offscreen() {
        if(display==EGL_NO_DISPLAY) return;
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        if(context!=EGL_NO_CONTEXT) eglDestroyContext(display,context);
        if(surface!=EGL_NO_SURFACE) eglDestroySurface(display,surface);
        eglTerminate(display); eglReleaseThread();
    }
};

void label(cv::Mat& image,const char* text,int x,int y,double size,cv::Scalar color) {
    cv::putText(image,text,{x,y},cv::FONT_HERSHEY_DUPLEX,size,color,1,cv::LINE_AA);
}
}

struct WorkshopRenderer::Scene {
    Offscreen gl;
    const W& world;
    int width,height;
    GLuint geometry;
    cv::Mat raw,bgr,i420,plan;
    static const int mapSize=96;
    explicit Scene(int w,int h,const W& workshop): world(workshop),width(w),height(h),
        raw(h,w,CV_8UC3),plan(mapSize,mapSize,CV_8UC3) {
        gl.open(w,h);
        glViewport(0,0,w,h);
        glEnable(GL_DEPTH_TEST); glEnable(GL_LIGHTING); glEnable(GL_LIGHT0);
        glEnable(GL_COLOR_MATERIAL); glColorMaterial(GL_FRONT_AND_BACK,GL_AMBIENT_AND_DIFFUSE);
        glEnable(GL_NORMALIZE); glShadeModel(GL_SMOOTH);
        const GLfloat amb[]={.54f,.56f,.58f,1},sun[]={.78f,.75f,.68f,1};
        glLightModelfv(GL_LIGHT_MODEL_AMBIENT,amb);
        glLightfv(GL_LIGHT0,GL_DIFFUSE,sun); glLightfv(GL_LIGHT0,GL_SPECULAR,sun);
        const GLfloat air[]={.66f,.71f,.72f,1};
        glEnable(GL_FOG); glFogi(GL_FOG_MODE,GL_LINEAR); glFogfv(GL_FOG_COLOR,air);
        glFogf(GL_FOG_START,12); glFogf(GL_FOG_END,40);
        const GLuint slab=concrete(world);
        const GLuint east=signTexture("EAST  /  03","MAIN AISLE     >     EAST GATE",{103,213,226});
        const GLuint west=signTexture("WEST  /  01","MAIN AISLE     >     LOADING",{103,213,226});
        const GLuint north=signTexture("NORTH  /  02","TANK FARM     /     DRUM STORE",{150,221,174});
        const GLuint south=signTexture("SOUTH  /  04","LOADING     /     REACTORS",{126,168,234});
        const GLuint tank=signTexture("A   TANKS","PROCESS STORAGE",{146,210,168});
        const GLuint reactor=signTexture("C   REACTORS","PROCESS VESSELS",{99,182,243});
        const GLuint drums=signTexture("B   DRUMS","MATERIAL STORE",{215,185,104});
        const GLuint dock=signTexture("D   LOADING","DISPATCH AREA",{143,169,219});

        geometry=glGenLists(1); glNewList(geometry,GL_COMPILE);
        floorAndRoof(slab); structure(world);
        for(const auto& p:world.Props()) shadow(p);
        for(const auto& p:world.Props()) equipment(p);

        // Suspended, double-sided direction boards over the central aisle.
        for(double x:{9.0,17.8}) {
            for(double y:{12.46,14.54}) pipe(x,y,3.30,0,0,1.32,.023,dark);
            box(x,13.5,2.69,.10,2.4,.65,dark);
            sign(east,x-.052,13.5,2.72,0,-1,2.34,.57);
            sign(west,x+.052,13.5,2.72,0,1,2.34,.57);
        }
        sign(east,22.47,13.5,2.1,0,-1,2.7,.66);
        sign(west,1.53,13.5,2.1,0,1,2.7,.66);
        sign(north,12,22.47,2.1,1,0,2.7,.66);
        sign(south,12,1.53,2.1,-1,0,2.7,.66);
        sign(tank,5.25,15.42,1.72,1,0,1.45,.40);
        sign(dock,5.25,11.58,1.72,-1,0,1.45,.40);
        sign(drums,18.75,15.42,1.72,1,0,1.45,.40);
        sign(reactor,18.75,11.58,1.72,-1,0,1.45,.40);
        glEndList();

        // North always points up. Use the same geometry as the camera and the chassis.
        const int cell=mapSize/W::kGridSize;
        for(int y=0;y<W::kGridSize;++y) for(int x=0;x<W::kGridSize;++x) {
            auto c=world.CellAt(x,y);
            cv::Scalar color(51,57,54);
            if(W::IsWallCell(c)) color=cv::Scalar(108,122,118);
            else if(c==W::CELL_FLOOR_WALKWAY) color=cv::Scalar(91,115,111);
            else if(c==W::CELL_FLOOR_HAZARD) color=cv::Scalar(55,65,67);
            cv::rectangle(plan,{x*cell,(W::kGridSize-1-y)*cell,cell,cell},color,-1);
        }
        for(const auto& p:world.Props()) if(p.solid)
            cv::circle(plan,mapPoint(p.x,p.y),std::max(1,int(std::round(p.radius*mapSize/W::kWorldSize))),{121,142,149},-1);
        label(plan,"A",13,22,.38,{156,227,192}); label(plan,"B",67,22,.38,{222,206,151});
        label(plan,"D",13,78,.38,{159,191,229}); label(plan,"C",68,78,.38,{121,193,241});
    }
    cv::Point mapPoint(double x,double y) const {
        return {cvRound(x*mapSize/W::kWorldSize),mapSize-1-cvRound(y*mapSize/W::kWorldSize)};
    }

    void instruments(const SimRobot::Snapshot& s,double view) {
        int left=width-mapSize-12, top=height-mapSize-12;
        cv::rectangle(bgr,{left-3,top-20,mapSize+6,mapSize+23},{39,45,41},-1);
        label(bgr,"PLAN",left,top-6,.34,{218,231,223});
        label(bgr,"N",left+80,top-6,.34,{161,222,191});
        cv::arrowedLine(bgr,{left+92,top-5},{left+92,top-15},{161,222,191},1,cv::LINE_AA,0,.35);
        cv::Mat map=bgr(cv::Rect(left,top,mapSize,mapSize)); plan.copyTo(map);
        const auto at=mapPoint(s.x,s.y);
        auto ahead=[&](double a,double length) {
            return at+cv::Point(cvRound(length*std::cos(a)),cvRound(-length*std::sin(a)));
        };
        cv::line(map,at,ahead(view-.68,15),{188,223,206},1,cv::LINE_AA);
        cv::line(map,at,ahead(view+.68,15),{188,223,206},1,cv::LINE_AA);
        const cv::Point arrow[]={ahead(s.yaw,7),ahead(s.yaw+2.5,5),ahead(s.yaw-2.5,5)};
        cv::fillConvexPoly(map,arrow,3,{75,208,255},cv::LINE_AA);

        int bearing=(cvRound(90-view*deg)%360+360)%360;
        const char* directions[]={"N","NE","E","SE","S","SW","W","NW"};
        char heading[48]; std::snprintf(heading,sizeof heading,"VIEW   %s   %03d deg",directions[((bearing+22)/45)%8],bearing);
        cv::rectangle(bgr,{10,height-50,169,39},{39,45,41},-1);
        cv::rectangle(bgr,{10,height-50,3,39},{78,206,239},-1);
        label(bgr,world.ZoneNameAt(s.x,s.y),20,height-34,.39,{229,237,230});
        label(bgr,heading,20,height-18,.34,{158,210,214});
        if (s.obstacle_clearance <= SimRobot::kObstacleSlowDistance) {
            const cv::Scalar accent(82, 94, 255);
            const int top = height - 83;
            cv::rectangle(bgr, {10, top, 189, 26}, {33, 36, 37}, -1);
            cv::rectangle(bgr, {10, top, 3, 26}, accent, -1);
            char warning[48];
            const char* status = s.obstacle_stopped ? "STOP" : s.obstacle_limited ? "SLOW DOWN" : "OBSTACLE";
            std::snprintf(warning, sizeof warning, "%s %s   %.2f m",
                          s.reversing ? "REAR" : "FRONT", status, s.obstacle_clearance);
            label(bgr, warning, 19, top + 17, .40, accent);
        }
        if(s.estop) cv::rectangle(bgr,{1,1,width-2,height-2},{57,57,218},3);
    }

    void render(AVFrame& dst,const SimRobot::Snapshot& s) {
        const double yaw=s.yaw+s.pan_deg/deg, pitch=s.tilt_deg/deg;
        glClearColor(.64,.69,.71,1); glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        glMatrixMode(GL_PROJECTION); glLoadIdentity(); gluPerspective(56,double(width)/height,.09,48);
        glMatrixMode(GL_MODELVIEW); glLoadIdentity();
        gluLookAt(s.x,s.y,W::kCamHeight,s.x+std::cos(yaw)*std::cos(pitch),s.y+std::sin(yaw)*std::cos(pitch),
                  W::kCamHeight+std::sin(pitch),0,0,1);
        const GLfloat sun[]={-0.52f,0.34f,0.87f,0};
        glLightfv(GL_LIGHT0,GL_POSITION,sun);
        glCallList(geometry);
        glPixelStorei(GL_PACK_ALIGNMENT,1); glReadPixels(0,0,width,height,GL_BGR,GL_UNSIGNED_BYTE,raw.data);
        cv::flip(raw,bgr,0); instruments(s,yaw);
        cv::cvtColor(bgr,i420,cv::COLOR_BGR2YUV_I420);
        const uint8_t* src=i420.ptr();
        for(int i=0;i<3;++i) {
            int w=i?width/2:width,h=i?height/2:height;
            for(int row=0;row<h;++row,src+=w)
                std::memcpy(dst.data[i]+row*dst.linesize[i],src,w);
        }
    }
};

WorkshopRenderer::WorkshopRenderer(int w,int h,const WorkshopWorld& world)
    : scene_(new Scene(w,h,world)) {}
WorkshopRenderer::~WorkshopRenderer() = default;
void WorkshopRenderer::Render(AVFrame& frame,const SimRobot::Snapshot& pose) { scene_->render(frame,pose); }
