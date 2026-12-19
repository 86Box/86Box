/* SPDX-License-Identifier: GPL-2.0-or-later
 * One head at a time. The overview contains measured angular bins, never
 * padding from the compatibility image. Close views use exact Q48 edges.
 * Included by ps_viewer.cpp after Recording and Scope. */
#ifndef PS_SURFACE_H
#define PS_SURFACE_H
#include <atomic>
#include <memory>

namespace surface {
constexpr double tau=6.283185307179586;
constexpr QRgb missing=qRgb(26,38,53),invalid=qRgb(224,84,108),blank=qRgb(39,44,74);
static QRgb ramp(double t){
    static constexpr QRgb colors[]={qRgb(30,34,72),qRgb(41,65,123),qRgb(37,114,163),
        qRgb(21,166,175),qRgb(108,217,185),qRgb(246,230,136),qRgb(255,154,73)};
    double f=std::clamp(t,0.,1.)*6;
    int i=std::min(int(f),5);f-=i;
    auto a=colors[i],b=colors[i+1];
    return qRgb(qRed(a)+(qRed(b)-qRed(a))*f,qGreen(a)+(qGreen(b)-qGreen(a))*f,
                qBlue(a)+(qBlue(b)-qBlue(a))*f);
}
static QRgb polarity(int value){
    int u=std::abs(value);
    return value<0?qRgb(42+u*30/32768,56+u*62/32768,88+u*128/32768):
                   qRgb(42+u*48/32768,56+u*178/32768,88+u*106/32768);
}
struct Geometry {
    double outer=1,pitch=0;
    bool mm=false;
    void set(const Recording &r){
        // Use the simulator's track centres, falling back to normalized
        // radii when geometry was customized or isn't in the profile.
        int n=r.cylinders;
        double tpi=0;outer=58;
        if(r.profile=="seagate-st225"&&n==615){outer=57;tpi=588;}
        if((r.profile=="seagate-st506"||r.profile=="seagate-st506-early")&&n==153)tpi=255;
        if(r.profile=="seagate-st412"&&n==306)tpi=345;
        if(r.profile=="seagate-st251"&&n==820)tpi=777;
        if(r.profile=="miniscribe-4020"&&n==480)tpi=588;
        if(r.profile=="miniscribe-8425"&&n==615){outer=44;tpi=804;}
        mm=tpi>0;
        if(mm)pitch=25.4/tpi;
        else{pitch=.47/n;outer=1.-pitch*.5;}
    }
    double rim()const{return outer+.5*pitch;}
    double rad(double c)const{return (outer-pitch*c)/rim();}
    double fromRad(double r)const{return (1.-r)*rim()/pitch;}
};
struct Bin {
    int count=-1; // -1 absent, -2 damaged
    uint16_t strength=0,width=0;
    uint32_t passes=0;
};
struct Map {
    Geometry geo;
    int rows=0,cols=2048,head=0;
    int failures=0,tracks=0;
    uint64_t edges=0;
    QString error;
    std::vector<Bin> bins;
    double low[4]={},high[4]={};
    const Bin &get(int c,double angle)const{
        return bins[size_t(c)*cols+std::clamp(int(angle*cols),0,cols-1)];
    }
    double metric(int type,int c,const Bin &b)const{
        if(type==0)return b.count*double(cols)/(geo.mm?tau*(geo.outer-c*geo.pitch):360.);
        if(type==1)return b.strength/32768.;
        if(type==2)return b.width;
        return b.passes;
    }
    void scan(const QString &file,int h,int expectedRows,int expectedHeads,std::atomic<int> &progress){
        Recording r;
        if(!r.open(file)||r.cylinders!=expectedRows||r.heads!=expectedHeads||h>=r.heads){
            error="Cannot open this surface. Reopen the recording.";return;
        }
        head=h;rows=r.cylinders;geo.set(r);
        while(size_t(rows)*cols>4194304)cols/=2;
        bins.resize(size_t(rows)*cols);
        Query q(r.db,"SELECT tile,passes,crc,data FROM ring_tiles WHERE band=? ORDER BY tile");
        if(!q.q){error="Track map unavailable";return;}
        Points tmp(PS_DOMAIN_LIMIT);
        int per=cols/64;
        for(int c=0;c<rows;c++){
            if(QThread::currentThread()->isInterruptionRequested())return;
            if(r.base){
                h_track t;
                if(!h_read(r.base,r.db,3,c*r.heads+h,&t,tmp.data())){
                    failures+=64;
                    for(int j=0;j<cols;j++)bins[size_t(c)*cols+j].count=-2;
                    continue;
                }
                tracks+=t.mask!=0;edges+=t.n;
                unsigned k=0;
                for(int j=0;j<cols;j++){
                    if(!((t.mask>>(j/per))&1))continue;
                    Bin &b=bins[size_t(c)*cols+j];
                    unsigned start=k;uint64_t s=0,w=0;
                    while(k<t.n&&tmp[k].at<(j+1)*(PS_TURN/cols)){
                        s+=std::abs(int(tmp[k].level));w+=tmp[k++].width;
                    }
                    b.count=k-start;b.passes=t.passes[j/per];
                    if(b.count){b.strength=uint16_t(s/b.count);b.width=uint16_t(w/b.count);}
                }
                progress.store((c+1)*95/rows);continue;
            }
            q.bind(c*r.heads+h);
            int rc,prev=-1,nTrack=0;
            while((rc=q.step())==SQLITE_ROW){
                if(q.num(0)<=prev||q.num(0)>=64){error="Invalid tile index";return;}
                int t=prev=int(q.num(0));
                Bin *row=bins.data()+size_t(c)*cols+t*per;
                int n=-1;
                if(q.num(1)>=0&&q.num(1)<=UINT32_MAX&&sqlite3_column_type(q.q,3)==SQLITE_BLOB){
                    auto src=(const unsigned char*)sqlite3_column_blob(q.q,3);
                    int bytes=sqlite3_column_bytes(q.q,3);
                    if((src||!bytes)&&ps_tile_digest(src,bytes)==q.num(2))
                        n=ps_tile_decode(r.version,t,src,bytes,tmp.data());
                }
                if(n<0||nTrack+n>int(PS_DOMAIN_LIMIT)){
                    failures++;
                    for(int i=0;i<per;i++)row[i].count=-2;
                    continue;
                }
                nTrack+=n;edges+=n;
                int k=0;
                for(int i=0;i<per;i++){
                    uint64_t end=t*tileLen+(i+1)*(tileLen/per);
                    uint64_t s=0,w=0;int first=k;
                    for(;k<n&&tmp[k].at<end;k++){
                        s+=std::abs(int(tmp[k].level));w+=tmp[k].width;
                    }
                    Bin &b=row[i];b.count=k-first;b.passes=uint32_t(q.num(1));
                    if(b.count){b.strength=uint16_t(s/b.count);b.width=uint16_t(w/b.count);}
                }
            }
            if(rc!=SQLITE_DONE){error="Surface read interrupted. Refresh to retry.";return;}
            if(prev>=0)tracks++;
            sqlite3_reset(q.q);
            progress.store((c+1)*95/rows);
        }
        // Robust contrast for field and width, including sparse images.
        std::vector<float> sample;
        for(int mode=0;mode<4;mode++){
            if(QThread::currentThread()->isInterruptionRequested())return;
            sample.clear();
            for(int c=0;c<rows;c++)for(int j=0;j<cols;j++){
                const Bin &b=bins[size_t(c)*cols+j];
                if(b.count>0||(mode==3&&!b.count))sample.push_back(float(metric(mode,c,b)));
            }
            if(sample.empty()){high[mode]=1;continue;}
            size_t k=mode==3?0:sample.size()/200;
            std::nth_element(sample.begin(),sample.begin()+k,sample.end());
            double l=sample[k];
            k=sample.size()-1-k;
            std::nth_element(sample.begin(),sample.begin()+k,sample.end());
            double u=sample[k];
            if(mode==0||mode==3)l=0;
            if(u<=l){l=0;u=std::max(1.,u);}
            low[mode]=l;high[mode]=u;
        }
    }
};

// A small demand cache for the actual recorded polarity, shared between
// the disc and the cross-track strip. No synthetic sign in unsaved gaps.
struct Slice {Points v;QRgb empty=missing;};
struct Samples {
    QCache<int,Slice> cache{32768}; // KiB, including a minimum cost per tile
    Recording *rec=nullptr;int head=0;
    Points tmp;
    Slice *tile(int c,int t){
        int key=c*64+t;
        if(auto *found=cache.object(key))return found;
        if(rec->base){
            tmp.resize(PS_DOMAIN_LIMIT);h_track track;
            bool ok=h_read(rec->base,rec->db,3,c*rec->heads+head,&track,tmp.data());
            unsigned i=0;
            for(int j=0;j<64;j++){
                auto *s=new Slice;
                if(!ok)s->empty=invalid;
                else if((track.mask>>j)&1){
                    unsigned start=i;
                    while(i<track.n&&tmp[i].at<(j+1)*tileLen)i++;
                    s->v.assign(tmp.begin()+start,tmp.begin()+i);s->empty=blank;
                }
                cache.insert(c*64+j,s,1+int(s->v.size()*sizeof(ps_domain)/1024));
            }
            return cache.object(key);
        }
        auto *s=new Slice;
        Query q(rec->db,"SELECT crc,data FROM ring_tiles WHERE band=? AND tile=?");
        q.bind(c*rec->heads+head);
        if(q.q)sqlite3_bind_int(q.q,2,t);
        int rc=q.step();
        if(rc==SQLITE_ROW){
            auto p=(const unsigned char*)sqlite3_column_blob(q.q,1);
            int len=sqlite3_column_bytes(q.q,1);
            tmp.resize(PS_DOMAIN_LIMIT);
            int n=(sqlite3_column_type(q.q,1)==SQLITE_BLOB&&(p||!len)&&ps_tile_digest(p,len)==q.num(0))?
                ps_tile_decode(rec->version,t,p,len,tmp.data()):-1;
            if(n>=0)s->v.assign(tmp.begin(),tmp.begin()+n);
            s->empty=n<0?invalid:blank;
        }else if(rc!=SQLITE_DONE)s->empty=invalid;
        cache.insert(key,s,1+int(s->v.size()*sizeof(ps_domain)/1024));
        return s;
    }
    QRgb color(int c,double angle){
        uint64_t p=std::min(uint64_t(angle*PS_TURN),uint64_t(PS_MASK));
        int t=int(p/tileLen);
        auto *s=tile(c,t);
        auto it=std::upper_bound(s->v.begin(),s->v.end(),p,[](uint64_t x,const ps_domain &d){return x<d.at;});
        if(it!=s->v.begin())return polarity((it-1)->level);
        if(s->empty!=blank)return s->empty;
        for(int k=1;k<=64;k++){
            auto *prior=tile(c,(t+64-k)%64);
            if(prior->empty!=blank)return prior->empty;
            if(!prior->v.empty())return polarity(prior->v.back().level);
        }
        return blank;
    }
};
class Disc:public QWidget {
    QThread *worker=nullptr;
    unsigned generation=0;
    std::atomic<int> progress{0};
    QTimer ticker;
    bool running=false;
    QImage raster;
    QPointF pan,pressed,oldPan;
    bool dragging=false,moved=false;
    double zoom=1;
    int layer=0;
    const QColor gold{"#ffce78"},soft{"#9eb6cc"};
    int chartHeight()const{return height()-53;}
    static double baseFor(QSize s){return std::max(40.,std::min(s.width(),s.height()-53)*.5-34);}
    double base()const{return baseFor(size());}
    double radius()const{return base()*zoom;}
    QPointF centre()const{return QPointF(width()*.5,chartHeight()*.5)+pan;}
    static double theta(QPointF d){
        double f=std::atan2(d.x(),-d.y())/tau;
        return f<0?f+1:f;
    }
    bool domains()const{
        return data&&zoom>=48&&radius()*data->geo.pitch/data->geo.rim()>std::hypot(width(),height())/100.;
    }
    QPointF loc(double a,double r)const{return centre()+QPointF(std::sin(a*tau),-std::cos(a*tau))*r;}
    bool address(QPointF p,int &c,double &angle)const{
        if(!data||p.y()>=chartHeight())return false;
        QPointF d=p-centre();
        double row=data->geo.fromRad(std::hypot(d.x(),d.y())/radius());
        c=int(std::floor(row));angle=theta(d);
        if(c<0||c>=data->rows)return false;
        // A visible isolated track can be much narrower than a pixel.
        // Snap only if the pointer is over a missing subpixel track.
        double pitch=radius()*data->geo.pitch/data->geo.rim();
        if(pitch<1&&data->get(c,angle).count==-1){
            double best=1.5/pitch;
            int last=std::min(data->rows-1,int(row+best));
            for(int i=std::max(0,int(row-best));i<=last;i++){
                double gap=std::abs(i+.5-row);
                if(gap<best&&data->get(i,angle).count!=-1){best=gap;c=i;}
            }
        }
        return true;
    }
    void stop(){
        ++generation;ticker.stop();running=false;
        if(worker){worker->requestInterruption();worker->wait();delete worker;worker=nullptr;}
    }
    void invalidate(){raster=QImage();update();}
    void constrain(){
        double limit=std::max(0.,radius()-base()*.7);
        pan.setX(std::clamp(pan.x(),-limit,limit));
        pan.setY(std::clamp(pan.y(),-limit,limit));
        if(zoom==1)pan={};
        invalidate();
    }
    QString fmt(double t)const{
        if(domains())return t<0?"−1":"+1";
        return QString::number(t,'g',layer==1?5:4);
    }
    void renderDisc(){
        int h=chartHeight();
        raster=QImage(width(),h,QImage::Format_RGB32);
        raster.fill(QColor("#101b27"));
        if(!data)return;
        auto &m=*data;
        const double R=radius(),cx=centre().x(),cy=centre().y(),inner=m.geo.rad(m.rows-.5);
        const double perPixel=m.geo.rim()/m.geo.pitch/R;
        const double lo=m.low[layer],hi=m.high[layer];
        bool exact=domains();
        // Combine the radial span covered by each pixel. This keeps
        // isolated, subpixel tracks visible on a mostly blank platter.
        for(int y=0;y<h;y++){
            QRgb *line=(QRgb*)raster.scanLine(y);
            double dy=y+.5-cy;
            for(int x=0;x<width();x++){
                double dx=x+.5-cx,r=std::sqrt(dx*dx+dy*dy)/R;
                if(r<inner||r>=1.)continue;
                double f=theta({dx,dy});
                double cf=m.geo.fromRad(r);
                int cyl=std::clamp(int(cf),0,m.rows-1);
                if(exact){
                    line[x]=samples.color(cyl,f);
                    if((cf-cyl)/perPixel<.7)line[x]=qRgb(17,34,49);
                    continue;
                }
                int first=cyl,last=cyl;
                if(perPixel>1){
                    first=std::max(0,int(cf-perPixel*.5));last=std::min(m.rows-1,int(cf+perPixel*.5));
                }
                double total=0;int n=0;bool bad=false,empty=false;
                for(int c=first;c<=last;c++){
                    auto &b=m.get(c,f);
                    if(b.count==-2){bad=true;continue;}
                    if(!b.count)empty=true;
                    if(b.count>0||(layer==3&&!b.count)){total+=m.metric(layer,c,b);n++;}
                }
                line[x]=bad?invalid:n?ramp((total/n-lo)/(hi-lo)):empty?blank:
                      ((x+y)%8<2?qRgb(44,59,76):missing);
            }
        }
        QPainter p(&raster);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        auto ring=[&](double r,QColor col,double line=1){
            p.setPen(QPen(col,line));p.setBrush(Qt::NoBrush);p.drawEllipse(centre(),r,r);
        };
        if(zoom<5){
            ring(R+2,QColor("#648199"));ring(R+5,QColor("#243d52"),3);ring(inner*R-1,QColor("#6c8597"));
            for(int j=0;j<120;j++){
                double angle=j/120.;bool major=!(j%10);
                p.setPen(QPen(major?soft:QColor("#465d75"),major?1.4:1.));
                p.drawLine(loc(angle,R+5),loc(angle,R+(major?13:8)));
                if(major){
                    auto pt=loc(angle,R+22);
                    p.drawText(QRectF(pt.x()-24,pt.y()-10,48,20),Qt::AlignCenter,QString::number(j*3)+"°");
                }
            }
        }
        if(zoom==1){
            double hr=inner*R*.77;
            ring(hr,QColor("#375067"));ring(hr-4,QColor("#1c3348"),2);
            p.setPen(soft);
            p.drawText(QRectF(cx-75,cy-36,150,19),Qt::AlignCenter,QString("HEAD  %1").arg(m.head));
            QFont emphasized=p.font();emphasized.setBold(true);emphasized.setPointSize(13);p.setFont(emphasized);
            p.setPen(QColor("#dceaf5"));
            p.drawText(QRectF(cx-75,cy-14,150,28),Qt::AlignCenter,QLocale().toString(qulonglong(m.edges)));
            p.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));p.setPen(soft);
            p.drawText(QRectF(cx-75,cy+13,150,21),Qt::AlignCenter,"boundaries");
        }
    }
public:
    Samples samples;
    std::shared_ptr<Map> data;
    int cylinder=0;
    double angle=0;
    QString error;
    std::function<void(int,double)> select;
    std::function<void()> changed;
    explicit Disc(QWidget *parent):QWidget(parent){
        setMinimumSize(360,390);
        setMouseTracking(true);setAccessibleName("Recorded disc surface");
        connect(&ticker,&QTimer::timeout,this,[this]{update();});
    }
    ~Disc()override{stop();}
    bool busy()const{return running;}
    void scan(Recording *r,int h,bool refresh){
        if(!refresh&&samples.rec==r&&samples.head==h)return;
        stop();progress=0;
        samples.cache.clear();samples.rec=r;samples.head=h;
        data.reset();error.clear();invalidate();
        if(!r)return;
        auto next=std::make_shared<Map>();
        worker=QThread::create([this,next,path=r->file,h,n=r->cylinders,k=r->heads]{
            next->scan(path,h,n,k,progress);
        });
        connect(worker,&QThread::finished,this,[this,next,id=generation]{
            if(id!=generation)return;
            running=false;ticker.stop();error=next->error;
            if(error.isEmpty())data=next;
            invalidate();if(changed)changed();
        });
        ticker.start(100);running=true;worker->start(QThread::LowPriority);
    }
    void setLayer(int n){
        layer=n;
        // A measurement chosen in domain view should be immediately visible.
        if(domains())magnify(32.,QPointF(width()*.5,chartHeight()*.5));
        else invalidate();
    }
    void fit(){zoom=1;constrain();}
    void resizeEvent(QResizeEvent *e)override{
        if(e->oldSize().isValid())pan*=base()/baseFor(e->oldSize());
        constrain();
    }
    void magnify(double z,QPointF anchor){
        double old=zoom;zoom=std::clamp(z,1.,2048.);
        pan+=(anchor-centre())*(1.-zoom/old);
        constrain();
    }
    void follow(bool force=false){
        if(!data)return;
        if(!force&&(zoom==1||QRectF(0,0,width(),chartHeight()).contains(loc(angle,radius()*data->geo.rad(cylinder)))))return;
        pan=QPointF(-std::sin(angle*tau),std::cos(angle*tau))*(radius()*data->geo.rad(cylinder));
        constrain();
    }
    void focus(){
        if(!data)return;
        zoom=std::min(2048.,std::max(256.,data->rows*.2));
        follow(true);
    }
    void mousePressEvent(QMouseEvent *e)override{
        if(e->button()==Qt::RightButton){fit();return;}
        if(e->button()!=Qt::LeftButton)return;
        pressed=e->position();oldPan=pan;dragging=true;moved=false;
    }
    void mouseReleaseEvent(QMouseEvent *e)override{
        if(!dragging)return;
        dragging=false;int c;double f;
        if(!moved&&address(e->position(),c,f))select(c,f);
    }
    void mouseDoubleClickEvent(QMouseEvent *e)override{
        int c;double a;dragging=false;
        if(e->button()==Qt::LeftButton&&address(e->position(),c,a)){select(c,a);focus();}
        else fit();
    }
    void mouseMoveEvent(QMouseEvent *e)override{
        if(dragging&&zoom>1){
            QPointF d=e->position()-pressed;
            if(d.manhattanLength()>3)moved=true;
            if(moved){pan=oldPan+d;constrain();}
            return;
        }
        int c;double f;
        if(address(e->position(),c,f)){
            auto &b=data->get(c,f);
            auto text=QString("C%1   H%2   %3°").arg(c).arg(data->head).arg(f*360,0,'f',5);
            if(data->geo.mm)text+="   "+QString::number(data->geo.outer-data->geo.pitch*c,'f',3)+" mm";
            text+="\n"+(b.count<0?QString(b.count==-2?"Damaged tile":"No saved tile"):
                 QString("%1 boundaries in %2°   •   %3 writes").arg(b.count).arg(360./data->cols,0,'f',4).arg(b.passes));
            setToolTip(text);setCursor(Qt::CrossCursor);
        }else{setToolTip({});unsetCursor();}
    }
    void wheelEvent(QWheelEvent *e)override{
        if(data)magnify(zoom*std::pow(1.65,e->angleDelta().y()/120.),e->position());
        e->accept();
    }
    void paintEvent(QPaintEvent *)override{
        if(raster.size()!=QSize(width(),chartHeight()))renderDisc();
        QPainter p(this);p.fillRect(rect(),QColor("#101b27"));p.drawImage(0,0,raster);
        p.setPen(soft);
        if(!data){
            QString s=running?QString("Reading surface %1   •   %2%").arg(samples.head).arg(progress.load()):
                      error.isEmpty()?QString("No surface loaded"):error;
            p.drawText(rect(),Qt::AlignCenter,s);return;
        }
        p.setRenderHint(QPainter::Antialiasing);
        int h=chartHeight(),w=width();
        double R=radius(),r=R*data->geo.rad(cylinder);
        p.save();p.setClipRect(0,0,w,h);
        p.setPen(QPen(QColor(255,215,132,165),1.25));
        // Qt's raster backend clips very large ellipses. At high zoom
        // construct only the visible arc, in viewport coordinates.
        const double diagonal=std::hypot(w,h);
        if(r<diagonal)p.drawEllipse(centre(),r,r);
        else{
            const double a=theta(-pan),extent=diagonal/(r*tau);
            QPolygonF arc;
            for(int j=-64;j<=64;j++)arc.append(loc(a+j*extent/64,r));
            p.drawPolyline(arc);
        }
        p.setPen(QPen(QColor(255,225,172,140),1,Qt::DashLine));
        const double projection=QPointF::dotProduct(-pan,QPointF(std::sin(angle*tau),-std::cos(angle*tau)));
        double from=std::max(R*data->geo.rad(data->rows-.5),projection-diagonal);
        double to=std::min(R+6,projection+diagonal);
        if(to>from)p.drawLine(loc(angle,from),loc(angle,to));
        auto pt=loc(angle,r);
        p.setBrush(gold);p.setPen(QPen(QColor("#142334"),1.8));p.drawEllipse(pt,5.5,5.5);
        p.restore();
        if(zoom>1){
            QColor bg(12,23,35,215);
            p.fillRect(6,4,82,22,bg);p.fillRect(4,h-24,146,22,bg);p.fillRect(w-169,h-24,165,22,bg);
        }
        p.setPen(soft);
        p.drawText(QRect(10,4,125,22),Qt::AlignLeft|Qt::AlignVCenter,QString::number(zoom,'f',zoom<10&&zoom!=1?1:0)+"×");
        p.drawText(QRect(8,h-24,140,22),Qt::AlignLeft|Qt::AlignVCenter,QString("C%1   %2°").arg(cylinder).arg(angle*360,0,'f',3));
        QString status=QString("%1 / %2 tracks").arg(data->tracks).arg(data->rows);
        if(data->failures){p.setPen(QColor(invalid));status=QString("%1 damaged tiles").arg(data->failures);}
        p.drawText(QRect(w-164,h-24,153,22),Qt::AlignRight|Qt::AlignVCenter,status);
        p.setPen(QColor("#2b4258"));p.drawLine(0,h,w,h);p.setPen(soft);
        bool exact=domains();
        QString text=exact?"Signed remanence":layer==0?(data->geo.mm?"Boundaries / mm":"Boundaries / degree"):
                    layer==1?"Mean |M / Ms|":layer==2?"Mean width (Q32)":"Tile writes";
        p.drawText(QRect(10,h+4,w-20,20),Qt::AlignCenter,text);
        int g=w-144;
        for(int j=0;j<g;j++){
            p.setPen(QColor(exact?polarity(j*65535/g-32768):ramp(double(j)/g)));
            p.drawLine(j+72,h+30,j+72,h+38);
        }
        p.setPen(soft);
        p.drawText(QRect(0,h+22,65,24),Qt::AlignRight|Qt::AlignVCenter,fmt(exact?-1:data->low[layer]));
        p.drawText(QRect(w-65,h+22,65,24),Qt::AlignLeft|Qt::AlignVCenter,fmt(exact?1:data->high[layer]));
    }
};
// An unwrapped close-up shares its angular axis with the scope. Every
// row samples the same head on a neighboring physical cylinder.
class Strip:public QWidget {
    Disc *disc;Scope *scope;
    int rows()const{return disc->samples.rec?std::min(disc->samples.rec->cylinders,7):0;}
    int first()const{return std::clamp(disc->cylinder-3,0,disc->samples.rec->cylinders-rows());}
    int rowHeight()const{return (height()-31)/std::max(1,rows());}
public:
    Strip(Disc *d,Scope *s,QWidget *parent):QWidget(parent),disc(d),scope(s){
        setMinimumHeight(116);setMaximumHeight(184);
        setToolTip("Click a neighboring cylinder to follow its domains at this angle.");
        setAccessibleName("Magnetization on neighboring cylinders");
    }
    void mousePressEvent(QMouseEvent *e)override{
        const int row=int(e->position().y())-27;
        double f=(e->position().x()-100)/(width()-118.);
        if(row>=0&&row/rowHeight()<rows()&&f>=0&&f<1)
            disc->select(first()+row/rowHeight(),scope->start+f*scope->span);
    }
    void wheelEvent(QWheelEvent *e)override{
        scope->zoom(std::pow(2.,-e->angleDelta().y()/120.),
                    std::clamp((e->position().x()-100)/(width()-118.),0.,1.));
        e->accept();
    }
    void paintEvent(QPaintEvent *)override{
        QPainter p(this);p.fillRect(rect(),QColor("#101b27"));
        p.setPen(QColor("#b2c7dc"));p.drawText(12,18,"Track detail");
        if(!rows())return;
        const int w=width()-118,h=rowHeight();
        const bool coarse=scope->span>double(w)/20000;
        if(!coarse){
            p.fillRect(width()-192,8,11,11,QColor(polarity(-32768)));p.drawText(width()-175,18,"Negative");
            p.fillRect(width()-99,8,11,11,QColor(polarity(32767)));p.drawText(width()-82,18,"Positive");
        }else p.drawText(QRect(100,3,w,20),Qt::AlignRight|Qt::AlignVCenter,"Density   •   Zoom in for polarity");
        p.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        QImage strip(w,rows(),QImage::Format_RGB32);
        for(int i=0;i<rows();i++){
            int c=first()+i;
            auto *line=(QRgb*)strip.scanLine(i);
            for(int j=0;j<w;j++){
                double a=scope->start+scope->span*(j+.5)/w;
                if(!coarse)line[j]=disc->samples.color(c,a);
                else if(auto m=disc->data.get()){
                    auto &b=m->get(c,a);
                    line[j]=b.count<0?(b.count==-2?invalid:missing):b.count==0?blank:ramp(m->metric(0,c,b)/m->high[0]);
                }else line[j]=missing;
            }
            int y=27+h*i;
            p.drawImage(QRect(100,y,w,h-1),strip,QRect(0,i,w,1));
            QColor col(c==disc->cylinder?"#ffce78":"#a8bfd5");
            p.setPen(col);
            p.drawText(QRect(0,y,90,h),Qt::AlignRight|Qt::AlignVCenter,QString("C%1").arg(c));
            if(c==disc->cylinder)p.drawRect(99,y-1,w+1,h);
        }
        double x=scope->x(disc->angle);
        if(x>=100&&x<=100+w){
            p.setPen(QPen(QColor("#ffce78"),1.5));
            p.drawLine(QPointF(x,25),QPointF(x,27+h*rows()));
        }
    }
};
}
#endif
