/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native read-only angular recording inspector. Only the presentation
 * layer uses Qt. Both file formats use the same C decoder as the drive. */
#include <QtWidgets>
#include <sqlite3.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <vector>
extern "C" {
#include "ps_tile.h"
#include "ps_86h.h"
}
using Points = std::vector<ps_domain>;
static constexpr uint64_t tileLen=PS_TURN/64;
struct Query {
    sqlite3_stmt *q=nullptr;
    Query(sqlite3 *db,const char *sql){sqlite3_prepare_v2(db,sql,-1,&q,nullptr);}
    ~Query(){sqlite3_finalize(q);}
    int step(){return q?sqlite3_step(q):SQLITE_ERROR;}
    qint64 num(int i){return sqlite3_column_int64(q,i);}
    QString text(int i){return QString::fromUtf8((const char*)sqlite3_column_text(q,i));}
    void bind(qint64 v){if(q)sqlite3_bind_int64(q,1,v);}
};
struct Tile { bool saved=false; unsigned n=0,passes=0; };
struct Recording {
    sqlite3 *db=nullptr;
    ps_h *base=nullptr;
    int version=0,cylinders=0,heads=0,code=0,firstBand=0;
    QString profile,file;
    ~Recording(){sqlite3_close(db);h_close(base);}
    bool open(const QString &name){
        file=QFileInfo(name).absoluteFilePath();
        if(!h_open(file.toUtf8(),SQLITE_OPEN_READONLY,&db,&base))return false;
        sqlite3_busy_timeout(db,500);
        sqlite3_limit(db,SQLITE_LIMIT_LENGTH,4*1024*1024);
        if(sqlite3_exec(db,"PRAGMA trusted_schema=OFF;PRAGMA query_only=ON",nullptr,nullptr,nullptr)!=SQLITE_OK)return false;
        Query id(db,"PRAGMA application_id");
        if(id.step()!=SQLITE_ROW||(id.num(0)!=1347634737&&id.num(0)!=1347634738))return false;
        Query meta(db,"SELECT version,cylinders,heads FROM ring_meta WHERE id=1");
        if(meta.step()!=SQLITE_ROW||meta.num(0)<2||meta.num(0)>3||meta.num(1)<1||
           meta.num(1)>65536||meta.num(2)<1||meta.num(2)>256)return false;
        version=meta.num(0);cylinders=meta.num(1);heads=meta.num(2);
        Query medium(db,"SELECT profile,code FROM medium WHERE id=1");
        if(medium.step()==SQLITE_ROW){profile=medium.text(0).left(80);code=medium.num(1);}
        Query start(db,"SELECT band FROM ring_tiles ORDER BY band,tile LIMIT 1");
        firstBand=heads*cylinders;
        if(start.step()==SQLITE_ROW&&start.num(0)>=0&&start.num(0)<heads*cylinders)firstBand=start.num(0);
        if(base)for(int b=0;b<firstBand;b++)if(h_length(base,b)){firstBand=b;break;}
        if(firstBand==heads*cylinders)firstBand=0;
        return true;
    }
    bool read(int band,Points &v,std::array<Tile,64> &tiles,unsigned &bytes){
        if(base){
            h_track t;v.resize(PS_DOMAIN_LIMIT);
            if(!h_read(base,db,3,band,&t,v.data()))return false;
            v.resize(t.n);bytes=h_length(base,band);
            for(unsigned j=0;j<64;j++)tiles[j]={bool((t.mask>>j)&1),0,t.passes[j]};
            for(auto &d:v)tiles[d.at/tileLen].n++;
            return true;
        }
        Query q(db,"SELECT tile,passes,crc,data FROM ring_tiles WHERE band=? ORDER BY tile");
        q.bind(band);
        int rc,last=-1;
        v.resize(PS_DOMAIN_LIMIT);
        Points tmp(PS_DOMAIN_LIMIT);
        unsigned size=0;
        while((rc=q.step())==SQLITE_ROW){
            if(q.num(0)<=last||q.num(0)>=64||q.num(1)<0||q.num(1)>UINT32_MAX||
               sqlite3_column_type(q.q,3)!=SQLITE_BLOB)return false;
            last=q.num(0);
            auto data=(const unsigned char*)sqlite3_column_blob(q.q,3);
            int len=sqlite3_column_bytes(q.q,3);
            if((!data&&len)||ps_tile_digest(data,len)!=q.num(2))return false;
            int n=ps_tile_decode(version,last,data,len,tmp.data());
            if(n<0||size+unsigned(n)>PS_DOMAIN_LIMIT)return false;
            std::copy_n(tmp.begin(),n,v.begin()+size);
            size+=n;bytes+=len;
            tiles[last]={true,unsigned(n),unsigned(q.num(1))};
        }
        v.resize(size);
        return rc==SQLITE_DONE;
    }
};
class Scope:public QWidget {
public:
    Points v;
    std::array<Tile,64> tiles{};
    double start=0,span=1,rpm=3600;
    int selected=-1;
    QString empty="Open an .86h or .86d file or drop it here";
    std::function<void()> changed;
    std::function<void(int)> inspected;
    explicit Scope(QWidget *p):QWidget(p){
        setMinimumSize(430,300);setMouseTracking(true);setFocusPolicy(Qt::StrongFocus);
        setAccessibleName("Magnetic recording scope");
    }
    double turnUs()const{return 60e6/rpm;}
    double x(double at)const{return left+(at-start)/span*widthPlot();}
    int lower(double pos)const{
        return int(std::lower_bound(v.begin(),v.end(),pos*PS_TURN,
                       [](const ps_domain &d,double p){return d.at<p;})-v.begin());
    }
    int indexAt(double pos)const{
        int i=lower(pos);
        if(i>0&&(i==int(v.size())||pos*PS_TURN-v[i-1].at<v[i].at-pos*PS_TURN))--i;
        return i;
    }
    bool covered(double a,double b)const{
        for(int i=std::clamp(int(a*64),0,63);i<=std::min(63,int(b*64));i++)if(!tiles[i].saved)return false;
        return true;
    }
    double at(int i)const{return double(v[i].at)/PS_TURN;}
    double interval(int i)const{
        if(i)return covered(at(i-1),at(i))?at(i)-at(i-1):0.;
        double last=at(int(v.size())-1);
        return covered(last,1.)&&covered(0.,at(0))?1.-last+at(0):0.;
    }
    void window(double a,double s){
        span=std::clamp(s,1./16777216,1.);start=std::clamp(a,0.,1.-span);
        if(changed)changed();
        update();
    }
    void zoom(double factor,double f=.5){
        double s=std::clamp(span*factor,1./16777216,1.);
        window(start+f*(span-s),s);
    }
    void pick(int i,bool follow=false){
        if(v.empty())return;
        selected=std::clamp(i,0,int(v.size())-1);
        if(follow&&(at(selected)<start||at(selected)>start+span))
            window(at(selected)-span/2,span);
        if(inspected)inspected(selected);
        update();
    }
private:
    const int left=100;
    double widthPlot()const{return width()-left-18;}
    double fraction(double px)const{return std::clamp((px-left)/widthPlot(),0.,1.);}
    bool pressing=false,overview=false;
    double anchor=0,orig=0;
    void mousePressEvent(QMouseEvent *e)override{
        if(e->button()!=Qt::LeftButton)return;
        setFocus();anchor=e->position().x();orig=start;pressing=true;
        overview=e->position().y()<60;
        if(overview)window(fraction(anchor)-span/2,span);
        else pick(indexAt(start+fraction(anchor)*span));
    }
    void mouseMoveEvent(QMouseEvent *e)override{
        double px=e->position().x(),f=fraction(px);
        if(pressing){
            if(overview)window(f-span/2,span);
            else window(orig+(anchor-px)/widthPlot()*span,span);
        }else if(!v.empty()){
            int i=indexAt(start+f*span);
            if(e->position().y()<60){
                unsigned t=std::min(63u,unsigned(f*64));auto &b=tiles[t];
                setToolTip(b.saved?QString("Tile %1   •   %2 boundaries   •   %3 writes").arg(t).arg(b.n).arg(b.passes):
                         QString("Tile %1   •   No stored data").arg(t));
            }else setToolTip(QString("Nearest boundary %1 at %2 µs\nClick to inspect or double-click to zoom")
                         .arg(i).arg(at(i)*turnUs(),0,'f',6));
        }
    }
    void mouseReleaseEvent(QMouseEvent *)override{pressing=false;}
    void mouseDoubleClickEvent(QMouseEvent *e)override{
        double f=fraction(e->position().x());
        double pos=e->position().y()<60?f:start+span*f;
        double s=std::min(span/4,12./turnUs());window(pos-s/2,s);
        pick(indexAt(pos));
    }
    void wheelEvent(QWheelEvent *e)override{
        if(e->modifiers()&Qt::ShiftModifier)window(start-span*e->angleDelta().y()/600.,span);
        else zoom(std::pow(2.,-e->angleDelta().y()/120.),fraction(e->position().x()));
        e->accept();
    }
    void keyPressEvent(QKeyEvent *e)override{
        if(e->key()==Qt::Key_Left||e->key()==Qt::Key_Right)pick(selected+(e->key()==Qt::Key_Left?-1:1),true);
        else QWidget::keyPressEvent(e);
    }
    void paintEvent(QPaintEvent *)override{
        QPainter p(this);p.fillRect(rect(),QColor("#101b27"));
        QColor grid("#283d50"),soft("#9eb6cc"),green("#51dfb4"),blue("#75baff"),gold("#ffce78");
        p.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        int bottom=height()-32,top=82,mid=top+(bottom-top)*.57;
        const double w=widthPlot();
        auto label=[&](int y,QString s,QColor c){
            p.setPen(c);p.drawText(QRect(3,y-10,left-12,20),Qt::AlignRight|Qt::AlignVCenter,s);
        };
        label(27,"Track",soft);
        unsigned most=1;for(auto &b:tiles)most=std::max(most,b.n);
        for(int i=0;i<64;i++){
            int a=left+int(w*i/64),b=left+int(w*(i+1)/64);
            p.fillRect(a,12,b-a-1,31,QColor(35,52,68));
            if(tiles[i].saved){
                int h=2+int(29.*tiles[i].n/most);
                p.fillRect(a,43-h,b-a-1,h,QColor("#478da9"));
            }
        }
        p.setPen(QPen(gold,2));
        p.drawRect(QRectF(left+w*start,10,std::max(2.,w*span),35));
        p.setPen(soft);
        for(int i=0;i<=4;i++)p.drawText(QRectF(left+w*i/4-19,47,38,19),Qt::AlignCenter,QString::number(i*90)+"°");
        if(v.empty()){p.drawText(rect(),Qt::AlignCenter,empty);return;}
        const int center=(top+mid)/2;const double amp=(mid-top)*.38;
        label(center-int(amp),"+1",soft);label(center,"M / Ms",green);label(center+int(amp),"−1",soft);
        label(mid+14,"Δt",blue);label(bottom-4,"0 ns",soft);
        int a=lower(start),b=lower(start+span);
        double dtMax=1.;
        for(int i=a;i<b;i++)dtMax=std::max(dtMax,interval(i)*turnUs()*1000.);
        dtMax=std::ceil(dtMax/50)*50;
        label(mid+37,QString::number(dtMax,'g',4)+" ns",soft);
        p.setPen(grid);
        for(int j:{top,center,mid,mid+28,bottom})p.drawLine(left,j,int(left+w),j);
        int ticks=std::max(2,int(w/155));
        for(int j=0;j<=ticks;j++){
            double f=double(j)/ticks;
            int col=int(left+f*w);
            p.setPen(grid);p.drawLine(col,top,col,bottom);
            p.setPen(soft);
            QString t=QString::number((start+span*f)*turnUs(),'f',span*turnUs()<1?6:3)+" µs";
            p.drawText(QRect(!j?col-8:j==ticks?col-144:col-75,bottom+4,150,22),
                       (!j?Qt::AlignLeft:j==ticks?Qt::AlignRight:Qt::AlignCenter)|Qt::AlignVCenter,t);
        }
        p.save();p.setClipRect(QRectF(left,top,w,bottom-top+1));
        for(int i=0;i<64;i++)if(!tiles[i].saved){
            double x0=std::max(double(left),x(i/64.)),x1=std::min(left+w,x((i+1)/64.));
            if(x1>x0)p.fillRect(QRectF(x0,top,x1-x0,bottom-top),QBrush(QColor("#46505e"),Qt::BDiagPattern));
        }
        auto y=[&](int i){return center-amp*(v[i].level/32768.);};
        if(b-a<2*w){
            p.setPen(QPen(green,1.6));
            if(!a&&interval(0)>0){
                double yy=y(int(v.size())-1),xx=std::min(left+w,x(at(0)));
                p.drawLine(QPointF(left,yy),QPointF(xx,yy));
                if(b)p.drawLine(QPointF(xx,yy),QPointF(xx,y(0)));
            }
            for(int i=std::max(0,a-1);i<b;i++){
                double end=i+1<int(v.size())?at(i+1):1.;
                for(int t=int(v[i].at/tileLen)+1;t<64&&t/64.<=end;t++)if(!tiles[t].saved){end=t/64.;break;}
                double xx=std::max(double(left),x(at(i)));
                if(end>start)p.drawLine(QPointF(xx,y(i)),QPointF(std::min(left+w,x(end)),y(i)));
                if(i>0&&i>=a&&covered(at(i-1),at(i)))p.drawLine(QPointF(xx,y(i-1)),QPointF(xx,y(i)));
            }
        }else{
            // Preserve extrema when many reversals share a pixel.
            p.setPen(green);
            for(int i=a;i<b;){
                int col=int(x(at(i)));double low=y(i),high=low;
                while(++i<b&&int(x(at(i)))==col){low=std::min(low,y(i));high=std::max(high,y(i));}
                p.drawLine(col,int(low),col,int(high)+1);
            }
        }
        p.setPen(QPen(blue,b-a>500?1:2));
        for(int i=a;i<b;i++){
            double xx=x(at(i)),dt=interval(i)*turnUs()*1000.;
            if(!dt)continue;
            double yy=bottom-(bottom-mid-28)*dt/dtMax;
            p.drawLine(QPointF(xx,bottom),QPointF(xx,yy));
            if(b-a<120)p.drawEllipse(QPointF(xx,yy),2,2);
        }
        if(selected>=a&&selected<b){
            double xx=x(at(selected));p.setPen(QPen(gold,1.5));
            p.drawLine(QPointF(xx,top),QPointF(xx,bottom));
            p.setBrush(gold);p.drawEllipse(QPointF(xx,y(selected)),4,4);
        }
        p.restore();
    }
};
#include "ps_surface.h"
class Window:public QMainWindow {
    surface::Disc *disc;
    surface::Strip *strip;
    QComboBox *layer;
    Scope *scope;
    QSpinBox *cyl,*head,*rpm;
    QSlider *scroll;
    QLabel *track,*point,*stats,*mode;
    std::unique_ptr<Recording> rec;
    QAction *compact,*pack;
    QProcess *process;
public:
    Window(){
        resize(1300,800);setWindowTitle("86D Viewer");setAcceptDrops(true);
        auto *bar=addToolBar("Recording");bar->setMovable(false);bar->setIconSize(QSize(16,16));
        auto *file=menuBar()->addMenu("&File"),*view=menuBar()->addMenu("&View");
        auto action=[&](QMenu *menu,QString s,QKeySequence k,auto fun){
            auto *a=menu->addAction(s);a->setShortcut(k);bar->addAction(a);
            connect(a,&QAction::triggered,this,fun);return a;
        };
        auto *openFile=action(file,"&Open…",QKeySequence::Open,[this]{
            QString path=QFileDialog::getOpenFileName(this,"Open recording",{},"Magnetic recordings (*.86d *.86h *.psflux);;All files (*)");
            if(!path.isEmpty())load(path);
        });
        openFile->setIcon(style()->standardIcon(QStyle::SP_DialogOpenButton));
        bar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        action(file,"Refresh",QKeySequence::Refresh,[this]{read(false,true);});
        action(file,"Export CSV…",QKeySequence("Ctrl+E"),[this]{saveCsv();});
        compact=action(file,"Compact copy…",QKeySequence("Ctrl+Shift+S"),[this]{convert();});
        pack=action(file,"Save 86H…",QKeySequence("Ctrl+Shift+H"),[this]{convert(true);});
        pack->setEnabled(false);
        compact->setEnabled(false);
        file->addSeparator();file->addAction("Exit",QKeySequence::Quit,this,&QWidget::close);
        bar->addSeparator();
        action(view,"Zoom in",QKeySequence::ZoomIn,[this]{scope->zoom(.5);});
        action(view,"Zoom out",QKeySequence::ZoomOut,[this]{scope->zoom(2);});
        action(view,"Full turn",QKeySequence("Home"),[this]{scope->window(0,1);});
        action(view,"Inspect",QKeySequence("End"),[this]{
            double pos=scope->selected>=0?scope->at(scope->selected):scope->start+scope->span/2;
            double s=12./scope->turnUs();scope->window(pos-s*.5,s);
        });
        bar->addSeparator();
        auto *toggle=view->addAction("Surface");toggle->setCheckable(true);toggle->setChecked(true);
        toggle->setShortcut(QKeySequence("Ctrl+M"));bar->addAction(toggle);
        auto *fit=action(view,"Fit disc",QKeySequence("F"),[this]{disc->fit();});
        auto *domains=action(view,"Domains",QKeySequence("Ctrl+D"),[this]{disc->focus();});
        menuBar()->addAction("&Help",this,[this]{QMessageBox::information(this,"Reading the surface and scope",
          "Cylinder 0 is outermost. Angles increase clockwise from the top. Click a track or a neighboring row to inspect that angle. Scroll to zoom, drag to pan, double-click for signed domains and right-click to fit the disc. Pink marks unreadable tiles. Each head is scanned separately.\n\n"
          "The overview shows the boundary count in each of 64 tiles. Drag it to navigate. Scroll to zoom, drag the plot to pan, and click a boundary to inspect it. Arrow keys move the selection.\n\n"
          "Green shows stored remanence. Blue shows the preceding interval at the RPM you set. Gold marks the selection. Hatching indicates missing tiles. The plot excludes runtime head motion, coating scars and age-dependent readback effects.\n\n"
          "Refresh reloads the track. Use Compact copy with the VM stopped, and keep each sidecar paired with its original disk image.");});
        auto *panel=new QWidget;setCentralWidget(panel);auto *box=new QVBoxLayout(panel);
        auto *row=new QHBoxLayout;box->addLayout(row);
        auto spin=[&](QString text,int max){
            auto *l=new QLabel(text);row->addWidget(l);auto *s=new QSpinBox;
            l->setBuddy(s);s->setRange(0,max);s->setKeyboardTracking(false);row->addWidget(s);row->addSpacing(6);return s;
        };
        cyl=spin("&Cylinder",0);head=spin("&Head",0);
        rpm=spin("Display &RPM",20000);rpm->setRange(60,20000);rpm->setValue(3600);
        layer=new QComboBox;layer->setAccessibleName("Surface measurement");
        layer->addItems({"Transition density","Remanence strength","Transition width","Write passes"});
        row->addWidget(layer);
        row->addStretch();
        mode=new QLabel("Read only");row->addWidget(mode);
        track=new QLabel("Select a continuous track recording");track->setTextFormat(Qt::PlainText);
        box->addWidget(track);
        auto *split=new QSplitter(Qt::Horizontal);split->setChildrenCollapsible(false);
        disc=new surface::Disc(split);
        auto *right=new QWidget(split);auto *stack=new QVBoxLayout(right);
        stack->setContentsMargins(0,0,0,0);stack->setSpacing(4);
        scope=new Scope(right);strip=new surface::Strip(disc,scope,right);
        stack->addWidget(strip,1);stack->addWidget(scope,3);
        scroll=new QSlider(Qt::Horizontal);scroll->setRange(0,10000000);stack->addWidget(scroll);
        split->setSizes({620,660});box->addWidget(split,1);
        connect(layer,&QComboBox::currentIndexChanged,disc,&surface::Disc::setLayer);
        connect(toggle,&QAction::toggled,this,[this,fit,domains](bool show){
            disc->setVisible(show);strip->setVisible(show);layer->setVisible(show);
            fit->setEnabled(show);domains->setEnabled(show);
        });
        point=new QLabel("Click a transition to inspect it");point->setTextInteractionFlags(Qt::TextSelectableByMouse);
        point->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));box->addWidget(point);
        stats=new QLabel;statusBar()->addPermanentWidget(stats);
        statusBar()->showMessage("Click to inspect   •   Wheel to zoom   •   Drag to pan   •   Double-click for domains   •   F to fit disc");
        disc->changed=[this]{disc->follow();strip->update();};
        disc->select=[this](int c,double turn){
            if(!rec)return;
            if(c!=cyl->value()){QSignalBlocker guard(cyl);cyl->setValue(c);read(false);}
            double s=std::min(scope->span,12./scope->turnUs());
            scope->window(turn-s*.5,s);
            int i=scope->indexAt(turn);
            bool stored=scope->tiles[std::clamp(int(turn*64),0,63)].saved;
            if(stored&&!scope->v.empty()&&std::abs(scope->at(i)-turn)<=s/2)scope->pick(i);
            else{
                scope->selected=-1;disc->angle=turn;
                point->setText(QString("%1°    %2").arg(turn*360,0,'f',7)
                              .arg(stored?"No nearby transition":"Tile unavailable"));
                point->setToolTip({});disc->update();strip->update();scope->update();
            }
        };
        scope->changed=[this]{
            double a=scope->selected>=0?scope->at(scope->selected):-1;
            disc->angle=a>=scope->start&&a<=scope->start+scope->span?a:scope->start+scope->span*.5;
            disc->update();strip->update();
            QSignalBlocker block(scroll);
            scroll->setEnabled(scope->span<1);
            scroll->setValue(scope->span>=1?0:qRound(1e7*scope->start/(1.-scope->span)));
            stats->setText(QString("Window  %1 µs   •   %2 boundaries").arg(scope->span*scope->turnUs(),0,'f',4)
                            .arg(scope->lower(scope->start+scope->span)-scope->lower(scope->start)));
        };
        scope->inspected=[this](int i){
            disc->angle=scope->at(i);disc->follow();disc->update();strip->update();
            const auto &d=scope->v[i];unsigned t=d.at/tileLen;
            QString dt=scope->interval(i)>0?
                    QString::number(scope->interval(i)*scope->turnUs()*1000,'f',4)+" ns":"—";
            point->setText(QString("#%1   %2°   Δ %3   Q15 %4   Width %5   Born %6   Tile %7   Writes %8")
                 .arg(i).arg(scope->at(i)*360,0,'f',7).arg(dt).arg(d.level).arg(d.width).arg(d.born).arg(t).arg(scope->tiles[t].passes));
            point->setToolTip(QString("Position %1 / 2⁴⁸ turn   •   Width in 2⁻³² turns   •   Birth in 1/65536 years").arg(qulonglong(d.at)));
        };
        connect(scroll,&QSlider::valueChanged,this,[this](int s){scope->window(s*1e-7*(1.-scope->span),scope->span);});
        connect(cyl,&QSpinBox::valueChanged,this,[this]{read(false);});
        connect(head,&QSpinBox::valueChanged,this,[this]{read(false);});
        connect(rpm,&QSpinBox::valueChanged,this,[this](int n){
            scope->rpm=n;scope->changed();scope->update();if(scope->selected>=0)scope->inspected(scope->selected);
        });
        scroll->setEnabled(false);process=new QProcess(this);
        connect(process,&QProcess::readyReadStandardOutput,this,[this]{
            statusBar()->showMessage(QString::fromLocal8Bit(process->readAllStandardOutput()).trimmed());
        });
        connect(process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){
            if(e==QProcess::FailedToStart){compact->setEnabled(true);pack->setEnabled(true);QMessageBox::warning(this,"Converter",process->errorString());}
        });
        connect(process,&QProcess::finished,this,[this](int rc,QProcess::ExitStatus exit){
            compact->setEnabled(true);pack->setEnabled(true);
            if(rc||exit!=QProcess::NormalExit){
                statusBar()->showMessage("Conversion failed");
                QMessageBox::warning(this,"Conversion failed",QString::fromLocal8Bit(process->readAllStandardError()));
            }else statusBar()->showMessage("Compact copy verified and saved. Original unchanged.");
        });
    }
    bool load(const QString &path,bool quiet=false){
        auto r=std::make_unique<Recording>();
        if(!r->open(path)){
            if(!quiet)QMessageBox::warning(this,"Cannot open recording","Choose an 86H or v2/v3 86D continuous track recording. Check that any .delta belongs to this base.");
            return false;
        }
        rec=std::move(r);
        QSignalBlocker a(cyl),b(head);
        cyl->setRange(0,rec->cylinders-1);head->setRange(0,rec->heads-1);
        cyl->setValue(rec->firstBand/rec->heads);head->setValue(rec->firstBand%rec->heads);
        setWindowTitle(QFileInfo(path).fileName()+" — 86D Viewer");
        mode->setText(QString("%1   •   %2   •   %3 × %4   •   Read only")
            .arg(h_legacy(rec->base)?QString("86H + legacy delta"):rec->base?QString("86BH v1"):QString("Legacy v%1").arg(rec->version)).arg(rec->code==1?"MFM":rec->code==2?"RLL (2,7)":"Raw")
            .arg(rec->cylinders).arg(rec->heads));
        compact->setEnabled(process->state()==QProcess::NotRunning);
        compact->setText(rec->base?"Export legacy 86D…":"Compact legacy copy…");
        if(h_legacy(rec->base))statusBar()->showMessage("Legacy delta loaded. Use Save 86H to create a writable single file.");
        else if(h_incomplete(rec->base))statusBar()->showMessage("Interrupted write. Displaying the last complete transaction.");
        else statusBar()->showMessage("Click to inspect   •   Wheel to zoom   •   Drag to pan   •   Double-click for domains   •   F to fit disc");
        pack->setEnabled(compact->isEnabled());
        return read(true);
    }
    bool read(bool initial,bool refresh=false){
        if(!rec)return false;
        if(refresh&&rec->base){
            auto next=std::make_unique<Recording>();
            if(!next->open(rec->file)||next->heads!=rec->heads||next->cylinders!=rec->cylinders){
                statusBar()->showMessage("Cannot refresh the 86H recording. Check the file and retry.");return false;
            }
            rec=std::move(next);
        }
        if(initial)disc->fit();
        disc->cylinder=cyl->value();disc->scan(rec.get(),head->value(),initial||refresh);
        auto *s=scope;unsigned bytes=0;
        s->selected=-1;s->tiles={};s->v.clear();
        point->setText("No boundary selected");
        point->setToolTip({});
        bool ok=rec->read(cyl->value()*rec->heads+head->value(),s->v,s->tiles,bytes);
        if(!ok){s->tiles={};s->v.clear();}
        s->empty=ok?"No stored boundaries on this track":"Cannot read this track. Check the file or retry with Refresh.";
        unsigned stored=0;for(auto &t:s->tiles)stored+=t.saved;
        track->setText(ok?QString("%1     %2 boundaries    •    %3 / 64 tiles stored    •    %4 KiB    •    %5")
            .arg(rec->profile).arg(QLocale().toString(qulonglong(s->v.size()))).arg(stored)
            .arg(bytes/1024.,0,'f',1).arg((rec->base?QString("base frame    •    "):QString())+
                (stored==64?"Full track":"Hatched tiles are absent")):"Track unavailable");
        if(initial&&!s->v.empty()){
            int i=int(s->v.size()/2);double span=12./s->turnUs();
            s->window(s->at(i)-span/2,span);s->pick(i);
        }else{
            s->window(initial?0:s->start,initial?1:s->span);
            if(!s->v.empty())s->pick(s->indexAt(s->start+s->span*.5));
        }
        return ok;
    }
    bool preview(bool domains){
        QElapsedTimer timer;timer.start();
        while(disc->busy()&&timer.elapsed()<60000){
            QCoreApplication::processEvents(QEventLoop::AllEvents,50);QThread::msleep(8);
        }
        if(!disc->data)return false;
        auto &m=*disc->data;
        if(m.head!=head->value()||m.rows!=rec->cylinders)return false;
        size_t count=0;
        for(int j=0;j<m.cols;j++)count+=std::max(0,m.bins[size_t(cyl->value())*m.cols+j].count);
        if(count!=scope->v.size())return false;
        if(domains){
            if(scope->v.empty())return false;
            int i=int(scope->v.size()/3);
            double a=scope->at(i);
            disc->select(cyl->value(),a);
            if(scope->selected!=i||disc->angle!=a||
               disc->samples.color(cyl->value(),a)!=surface::polarity(scope->v[i].level))return false;
            disc->focus();
        }
        return true;
    }
    void saveCsv(){
        if(!rec||scope->v.empty())return;
        auto dest=QFileDialog::getSaveFileName(this,"Export selected track","track.csv","CSV (*.csv)");
        if(dest.isEmpty())return;
        if(!dest.endsWith(".csv",Qt::CaseInsensitive))dest+=".csv";
        QSaveFile f(dest);
        if(f.open(QIODevice::WriteOnly)){
            QTextStream out(&f);
            out<<"cylinder,head,tile,writes,position_q48,level_q15,width_q32,born_q16\n";
            for(const auto &d:scope->v){
                unsigned t=d.at/tileLen;
                out<<cyl->value()<<','<<head->value()<<','<<t<<','<<scope->tiles[t].passes<<','
                   <<qulonglong(d.at)<<','<<d.level<<','<<d.width<<','<<d.born<<'\n';
            }
            out.flush();if(out.status()==QTextStream::Ok&&f.commit())return;
        }
        QMessageBox::warning(this,"Export failed",f.errorString());
    }
    void convert(bool toH=false){
        if(!rec||process->state()!=QProcess::NotRunning)return;
        auto dest=QFileDialog::getSaveFileName(this,"Save recording to a new file (stop VM before switching)",
                   rec->file+(toH?".86h":".compact.86d"),toH?"Native recording (*.86h *.86d)":"Legacy SQLite (*.86d)",nullptr,QFileDialog::DontConfirmOverwrite);
        if(dest.isEmpty())return;
        if(QFile::exists(dest)){QMessageBox::warning(this,"Choose a new file","The converter preserves existing files.");return;}
        QStringList args{rec->file,dest};
        if(toH){
            args.prepend("pack");
            if(!h_embedded(rec->base)&&(rec->file.endsWith(".img.86d",Qt::CaseInsensitive)||
                            rec->file.endsWith(".img.psflux",Qt::CaseInsensitive))){
                QString img=rec->file.left(rec->file.lastIndexOf('.'));
                if(QFileInfo::exists(img)&&QMessageBox::question(this,"Include disk image",
                    "Embed the matching raw disk image too? Stop the VM first.\n"+img)==QMessageBox::Yes)args.append(img);
            }
        }else if(rec->base)args.prepend("unpack");
        compact->setEnabled(false);pack->setEnabled(false);statusBar()->showMessage("Writing and checking a compact copy…");
        QString exe=QCoreApplication::applicationDirPath()+(toH||rec->base?"/ps_86h":"/ps_compact");
#ifdef Q_OS_WIN
        exe+=".exe";
#endif
        process->start(exe,args);
    }
    void closeEvent(QCloseEvent *e)override{
        if(process->state()!=QProcess::NotRunning){e->ignore();statusBar()->showMessage("Wait for the conversion to finish before closing.");}
        else QMainWindow::closeEvent(e);
    }
    void dragEnterEvent(QDragEnterEvent *e)override{
        if(e->mimeData()->hasUrls()&&e->mimeData()->urls().first().isLocalFile())e->acceptProposedAction();
    }
    void dropEvent(QDropEvent *e)override{if(e->mimeData()->hasUrls())load(e->mimeData()->urls().first().toLocalFile());}
};
int main(int argc,char **argv){
    QApplication app(argc,argv);
    Window w;auto args=app.arguments();
    bool preview=args.size()==4&&(args[1]=="--preview"||args[1]=="--domains");
    if(preview&&!w.load(args[2],true))return 2;
    if(!preview&&args.size()>1)w.load(args[1]);
    w.show();
    if(preview){
        if(!w.preview(args[1]=="--domains"))return 4;
        app.processEvents();
        return w.grab().save(args[3])?0:3;
    }
    return app.exec();
}
