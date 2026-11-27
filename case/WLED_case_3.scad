use <boards.scad>

$fn=32;

w = 40.2;
l = 63;
h = 29.0;

module DC_barrel1(cut=false){
    d = cut? 8 : 7.7;
    translate([0,0,-7.5]) cylinder(d=8.8, h=5);
    translate([0,0,-2.5]) cylinder(d=10.9, h=2.5);
    translate([0,0,0]) cylinder(d=d, h=5.5);
}

module DC_barrel(cut=false){
    d = cut? 11.9 : 11.5;
    translate([0,0,0]) cylinder(d=14, h=1.4);
    difference(){
        translate([0,0,0]) cylinder(d=d, h=20);
        translate([d*0.5,0,11]) cube([0.9,14,20+2],center=true);
        translate([-d*0.5,0,11]) cube([0.9,14,20+2],center=true);
    }
}

module tube(outer_radius=10, inner_radius=8, height=20){
    difference(){
        cylinder(r=outer_radius, h=height);
        translate([0,0,-1]) cylinder(r=inner_radius, h=height + 2);
    }
}

module round_rounded_rect(width, length, radius){ 
    w = width * 0.5;
    l = length * 0.5;
    hull(){
        translate([-w+radius, -l+radius,0]) sphere(radius);
        translate([-w+radius, l-radius,0]) sphere(radius);
        translate([w-radius, -l+radius,0]) sphere(radius);
        translate([w-radius, l-radius,0]) sphere(radius);
    }
}

module rounded_rect(width, length, radius){ 
    w = width * 0.5;
    l = length * 0.5;
    hull(){
        translate([-w+radius, -l+radius,0]) circle(radius);
        translate([-w+radius, l-radius,0]) circle(radius);
        translate([w-radius, -l+radius,0]) circle(radius);
        translate([w-radius, l-radius,0]) circle(radius);
    }
}

module lid(w, l, h, cut = false){
    h = cut? 10 : h;
    d = cut? 0 : 0.2; //(3 - 2.8 * 2)
    r = 3-(d/2);
    difference(){
        linear_extrude(h) rounded_rect(l-d, w-d, r);
        if (cut==false){
        //  screw holes
        translate([-l*0.5+4, w*0.5-4,-1]) cylinder(d=3.2, h=h+2);
        translate([-l*0.5+4,-w*0.5+4,-1]) cylinder(d=3.2, h=h+2);
        translate([l*0.5-4,w*0.5-4,-1]) cylinder(d=3.2, h=h+2);
        translate([l*0.5-4,-w*0.5+4,-1]) cylinder(d=3.2, h=h+2);
        
        translate([-l*0.5+4, w*0.5-4,h-1.55]) cylinder(d1=3.2, d2=6, h=1.6);
        translate([-l*0.5+4,-w*0.5+4,h-1.55]) cylinder(d1=3.2, d2=6, h=1.6);
        translate([l*0.5-4,w*0.5-4,h-1.55]) cylinder(d1=3.2, d2=6, h=1.6);
        translate([l*0.5-4,-w*0.5+4,h-1.55]) cylinder(d1=3.2, d2=6, h=1.6);

            
            translate([-51,27.5,-1]) cylinder(d=3.2, h=h+2);
            translate([-51,-27.5,-1]) cylinder(d=3.2, h=h+2);
            translate([51,27.5,-1]) cylinder(d=3.2, h=h+2);
            translate([51,-27.5,-1]) cylinder(d=3.2, h=h+2);
            
            //  heads
            translate([-51,27.5,1.5]) cylinder(d1=3.2, d2=6, h=h-1.4);
            translate([-51,-27.5,1.5]) cylinder(d1=3.2, d2=6, h=h-1.4);
            translate([51,27.5,1.5]) cylinder(d1=3.2, d2=6, h=h-1.4);
            translate([51,-27.5,1.5]) cylinder(d1=3.2, d2=6, h=h-1.4);
        }
        

        
        if (cut==false){
            //translate([0, w*0.25, h-0.5]) linear_extrude(2) rotate([0,0,0]) text("Beatline", size=8, valign="center", halign="center");
            //translate([0, -w*0.25, h-0.5]) linear_extrude(2) rotate([0,0,0]) text("ArtSwitch", size=10, valign="center", halign="center");
            translate([2.2,-12.5,-1]) cube([58,25,3]);
        }
    }
    ;

    if (cut){
        translate([-l*0.5+4, w*0.5-4,-10]) cylinder(d=2.85, h=12);
        translate([-l*0.5+4,-w*0.5+4,-10]) cylinder(d=2.85, h=12);
        translate([l*0.5-4,w*0.5-4,-10]) cylinder(d=2.85, h=12);
        translate([l*0.5-4,-w*0.5+4,-10]) cylinder(d=2.85, h=12);
    }
}

module interior(w, l, cut = false){
    raise = 3;
    translate([0,0,0]){
        translate([l*0.5-30, 0,raise+ 21.05]) rotate([180,0,0]) wt32_eth01_v3(cut);
        //translate([14,w*0.5 - 7.8,raise]) rotate([0,0,0]) duino_relay_5V(cut);
        //translate([-13,w*0.5 - 7.8,raise]) rotate([0,0,0]) duino_relay_5V(cut);
        //translate([-40,w*0.5 - 7.8,raise]) rotate([0,0,0]) duino_relay_5V(cut);
        translate([l*0.5-30,w*0.5+1.5,11.5]) rotate([90,0,0]) DC_barrel(cut);
    }
}
module case(w, l, h){
    difference(){
        union(){
            hull(){
                translate([0,0,0]) round_rounded_rect(l,w,2);
                translate([0,0,h-4]) round_rounded_rect(l,w,2);
            }
            translate([0,6,0]) hull(){
                translate([0,0,0]) round_rounded_rect(l,w+11,2);
                translate([0,0,2]) round_rounded_rect(l,w+11,2);
            }
        }
        
        
        //  hollow out
        difference(){
            w1 = w - 6;
            l1 = l - 6;
            translate([0,0,h*0.5]) cube([l1,w1,h-4+1], center=true);
            intersection(){
                d = 15;
                union(){
                    translate([0,0,18]){
                        translate([-l1*0.5,w1*0.5,-1]) cylinder(d=d, h=10);
                        translate([-l1*0.5,-w1*0.5,-1]) cylinder(d=d, h=10);
                        translate([l1*0.5,w1*0.5,-1]) cylinder(d=d, h=10);
                        translate([l1*0.5,-w1*0.5,-1]) cylinder(d=d, h=10);
                        
                        translate([-l1*0.5,w1*0.5,-1]) sphere(d=d);
                        translate([-l1*0.5,-w1*0.5,-1]) sphere(d=d);
                        translate([l1*0.5,w1*0.5,-1]) sphere(d=d);
                        translate([l1*0.5,-w1*0.5,-1]) sphere(d=d);            
                    }
                }
                //translate([0,0,16]) cube([l1,61,32], center=true);
            }
                        // cross brace
            translate([l*0.5-58,0,h-7]) cube([5, w, 4], center=true);
        }
        
        //  lid cutout
        translate([0,0,h-2-3]) lid(w-4, l-4, 3, cut=true);
        
        w2 = w - 12;
        l2 = w - 11;
    
        //  hang hole
        translate([l*0.5-5.5,w*0.5 + 6,-4]) cylinder(d=6, h=10);
        
        interior(w, l, true);
        
        // button hole
        translate([0,-w*0.5,h*0.35]) rotate([-90,0,0]) cylinder(d=8.9, h=6);
        
        
    }
    
    

    //  mounting points
    //translate([-50.6,w*0.5 - 22.1,0]) tube(3, 1.4,3);
    //translate([-23.6,w*0.5 - 22.1,0]) tube(3, 1.4,3);
    //translate([3.4,w*0.5 - 22.1,0]) tube(3, 1.4,3);

    //translate([-50.6+21.2,w*0.5 - 22.1,0]) tube(3, 1.4,3);
    //translate([-23.6+21.2,w*0.5 - 22.1,0]) tube(3, 1.4,3);
    //translate([3.4+21.2,w*0.5 - 22.1,0]) tube(3, 1.4,3);

    //  mounting point for WS32-Eth01
    //translate([8.4+21.2, 27.0,0]) tube(3, 1.4,3);


    //  labels
    //translate([16, w*0.5-0.4, 19]) rotate([90,0,180]) linear_extrude(1) text("S 1", size=4, valign="center", halign="center");
    //translate([-12, w*0.5-0.4, 19]) rotate([90,0,180]) linear_extrude(1) text("S 2", size=4, valign="center", halign="center");
    //translate([-38, w*0.5-0.4, 19]) rotate([90,0,180]) linear_extrude(1) text("S 3", size=4, valign="center", halign="center");
    //translate([30, w*0.5-0.4, 20]) rotate([90,0,180]) linear_extrude(1) text("5V DC", size=4, valign="center", halign="center");   
    translate([l*0.5-15, w*0.5-0.4, 12]) rotate([90,0,180]) linear_extrude(1) text("5V DC", size=4, valign="center", halign="center");  
}

//interior(w, l, false);
//case(w, l, h);
translate([0,0,h-5]) lid(w-4, l-4, 3, cut=false);

    

    
    
    
    