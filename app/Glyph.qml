import QtQuick

Canvas {
    id: glyph
    required property string symbol
    property color ink: "#234364"
    implicitWidth: 20
    implicitHeight: 20
    onInkChanged: requestPaint()
    onSymbolChanged: requestPaint()
    onPaint: {
        const c = getContext("2d")
        c.reset()
        c.scale(width/24,height/24)
        c.lineCap = "round"
        c.lineJoin = "round"
        c.strokeStyle = ink
        c.lineWidth = 1.8
        function path(points) {
            c.moveTo(points[0],points[1])
            for(let i=2; i<points.length; i+=2) c.lineTo(points[i], points[i+1])
        }
        function ring(x,y,r) {
            c.moveTo(x+r,y)
            c.arc(x,y,r,0,Math.PI*2)
        }
        c.beginPath()
        switch (symbol) {
        case "attach":
            c.moveTo(20,11); c.lineTo(11,20); c.bezierCurveTo(5,26,-3,17,3,11)
            c.lineTo(12,2.8); c.bezierCurveTo(16,-1,22,5,18,9)
            c.lineTo(9.6,17); c.bezierCurveTo(7.5,19,5,16,7,14); c.lineTo(15,6); break
        case "list":
            for (let y of [5,12,19]) { ring(4,y,.8); path([9,y,21,y]) }
            break
        case "checklist":
            for (let y of [7,17]) { path([2,y,4,y+2,8,y-2]); path([12,y,21,y]) }
            break
        case "quote": path([4,4,4,20]); path([10,6,21,6]); path([10,12,21,12]); path([10,18,17,18]); break
        case "undo": case "redo":
            if (symbol==="redo") { c.translate(24,0); c.scale(-1,1) }
            path([9,4,3,10,9,16]); c.moveTo(3,10); c.lineTo(13,10)
            c.bezierCurveTo(18,10,21,13,21,19); break
        case "document":
            path([14,2,5,2,5,22,19,22,19,7,14,2,14,7,19,7]); path([9,12,15,12]); path([9,16,14,16]); break
        case "folder":
            path([2,5,9,5,12,8,22,8,22,20,2,20,2,5]); path([2,10,22,10]); break
        case "download": path([12,3,12,15,7,10]); path([12,15,17,10]); path([4,16,4,21,20,21,20,16]); break
        case "search": ring(10,10,7); path([15.2,15.2,21,21]); break
        case "agents":
            c.roundedRect(3,4,18,14,3,3)
            path([8,18,8,21,12,18]); path([8,11,8,11.5]); path([12,11,12,11.5]); path([16,11,16,11.5]); break
        case "privacy":
            c.roundedRect(4,10,16,11,2,2)
            c.moveTo(7,10); c.lineTo(7,8); c.arc(12,8,5,Math.PI,2*Math.PI); c.lineTo(17,10)
            path([12,14,12,17]); break
        case "recall": ring(12,12,3.5); ring(12,12,8.5); break
        case "usage": path([4,4,4,20,21,20]); path([9,15,9,12]); path([14,15,14,5]); path([19,15,19,9]); break
        case "archive": c.roundedRect(2,4,20,5,1,1); path([4,9,4,20,20,20,20,9]); path([10,13,14,13]); break
        case "plus": path([5,12,19,12]); path([12,5,12,19]); break
        case "minus": path([5,12,19,12]); break
        case "close": path([6,6,18,18]); path([18,6,6,18]); break
        case "back": path([10,5,3,12,10,19]); path([4,12,21,12]); break
        case "activity": c.arc(12,12,9,-2.4,Math.PI); path([3,4,3,10,8,10]); path([12,7,12,12,16,14]); break
        case "settings":
            ring(12,12,3)
            for(let i=0;i<32;++i) {
                let a = (i+.5)*Math.PI/16, r=(i%4<2)?10:7.9
                let x=12+Math.cos(a)*r,y=12+Math.sin(a)*r
                if (i===0) c.moveTo(x,y); else c.lineTo(x,y)
            }
            c.closePath(); break
        case "filter":
            path([3,7,7,7]); path([13,7,21,7]); ring(10,7,2.7)
            path([3,17,12,17]); path([18,17,21,17]); ring(15,17,2.7); break
        case "home":
            for (const sign of [-1,1]) {
                c.save(); c.translate(12,0); c.scale(sign,1)
                c.moveTo(0,5); c.bezierCurveTo(0,1,6,1,6,5)
                c.bezierCurveTo(10,5,11,10,9,12)
                c.bezierCurveTo(12,16,9,19,7,19)
                c.bezierCurveTo(6,23,0,23,0,19); c.lineTo(0,5)
                c.moveTo(6,5); c.quadraticCurveTo(6,8,4,8)
                c.moveTo(9,12); c.quadraticCurveTo(6,11,5,14)
                c.moveTo(0,15); c.quadraticCurveTo(3,15,3,18)
                c.restore()
            }
            break
        case "float": c.roundedRect(2,4,20,16,2,2); c.roundedRect(11,11,8,6,1,1); break
        case "fit":
            path([4,9,4,4,9,4]); path([15,4,20,4,20,9]); path([4,15,4,20,9,20]); path([15,20,20,20,20,15]); break
        case "copy":
            c.roundedRect(8,8,12,13,2,2); path([5,16,3,16,3,3,15,3,15,5]); break
        case "check": path([4,12,10,18,20,6]); break
        case "arrow": path([9,5,16,12,9,19]); break
        case "chevron": path([6,9,12,15,18,9]); break
        }
        c.stroke()
    }
}
