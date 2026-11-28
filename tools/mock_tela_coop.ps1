# Mockup da tela CO-OP MODE (as mesmas medidas do painel.cpp), desenhado sobre um print da Options_Game.
# Medidas na imagem de referencia docs/prints/coop_referencia.webp (1672x941).
# Uso: powershell -File tools/mock_tela_coop.ps1 <print 1280x720 da Options_Game> <pasta sdcoop_ui (.dds)> <pasta das fontes> <saida.png> [host|convidado]
# O print tem a lista, a moldura e o selo nativos (no jogo o mod esconde): o mockup cobre o que sobra deles.
param([string]$fundo, [string]$ui, [string]$fontes, [string]$saida, [string]$papel = "host")
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Drawing.Text;
using System.IO;

public static class MockTelaCoop
{
    static Graphics g;
    static FontFamily din, pro;

    static Color C(int a, int r, int gg, int b) { return Color.FromArgb(a, r, gg, b); }

    // DXT5 -> Bitmap (as texturas que tools/graficos_do_jogo.py tira do UI.big)
    static Bitmap Dds(string p)
    {
        byte[] d = File.ReadAllBytes(p);
        int h = BitConverter.ToInt32(d, 12), w = BitConverter.ToInt32(d, 16);
        Bitmap bmp = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        int o = 128;
        for (int by = 0; by < (h + 3) / 4; by++)
            for (int bx = 0; bx < (w + 3) / 4; bx++) {
                int a0 = d[o], a1 = d[o + 1];
                ulong ab = 0;
                for (int i = 0; i < 6; i++) ab |= (ulong)d[o + 2 + i] << (8 * i);
                int[] al = new int[8];
                al[0] = a0; al[1] = a1;
                if (a0 > a1) for (int i = 0; i < 6; i++) al[2 + i] = ((6 - i) * a0 + (1 + i) * a1) / 7;
                else { for (int i = 0; i < 4; i++) al[2 + i] = ((4 - i) * a0 + (1 + i) * a1) / 5; al[6] = 0; al[7] = 255; }
                int c0 = BitConverter.ToUInt16(d, o + 8), c1 = BitConverter.ToUInt16(d, o + 10);
                uint cb = BitConverter.ToUInt32(d, o + 12);
                int[][] cs = new int[4][];
                cs[0] = Rgb(c0); cs[1] = Rgb(c1);
                cs[2] = new int[3]; cs[3] = new int[3];
                for (int k = 0; k < 3; k++) { cs[2][k] = (2 * cs[0][k] + cs[1][k]) / 3; cs[3][k] = (cs[0][k] + 2 * cs[1][k]) / 3; }
                for (int i = 0; i < 16; i++) {
                    int y = by * 4 + i / 4, x = bx * 4 + i % 4;
                    if (x >= w || y >= h) continue;
                    int[] c = cs[(cb >> (2 * i)) & 3];
                    bmp.SetPixel(x, y, Color.FromArgb(al[(int)((ab >> (3 * i)) & 7)], c[0], c[1], c[2]));
                }
                o += 16;
            }
        return bmp;
    }
    static int[] Rgb(int c) { return new int[] { ((c >> 11) & 31) * 255 / 31, ((c >> 5) & 63) * 255 / 63, (c & 31) * 255 / 31 }; }

    // Cobre um retangulo do print copiando a linha (ou coluna) de fora, com um escurecido.
    static void CobrirLinhas(Bitmap b, int x0, int x1, int y0, int y1, int yFonte, float escurecer)
    {
        for (int x = x0; x < x1; x++) {
            Color f = b.GetPixel(x, yFonte);
            for (int y = y0; y < y1; y++) {
                float t = (y1 - y0) > 1 ? (float)(y - y0) / (y1 - y0) : 0;
                float k = 1 - escurecer * (yFonte < y0 ? t : 1 - t);
                b.SetPixel(x, y, Color.FromArgb((int)(f.R * k), (int)(f.G * k), (int)(f.B * k)));
            }
        }
    }
    static void CobrirColunas(Bitmap b, int x0, int x1, int y0, int y1, int xFonte)
    {
        for (int y = y0; y < y1; y++) { Color f = b.GetPixel(xFonte, y); for (int x = x0; x < x1; x++) b.SetPixel(x, y, f); }
    }
    static void Interpolar(Bitmap b, int x0, int x1, int y0, int y1)
    {
        for (int x = x0; x < x1; x++) {
            Color a = b.GetPixel(x, y0 - 1), z = b.GetPixel(x, y1);
            for (int y = y0; y < y1; y++) {
                float t = (float)(y - y0 + 1) / (y1 - y0 + 1);
                b.SetPixel(x, y, Color.FromArgb((int)(a.R + (z.R - a.R) * t), (int)(a.G + (z.G - a.G) * t), (int)(a.B + (z.B - a.B) * t)));
            }
        }
    }

    static void Ret(float x0, float y0, float x1, float y1, Color c) { using (var br = new SolidBrush(c)) g.FillRectangle(br, x0, y0, x1 - x0, y1 - y0); }
    static void Borda(float x0, float y0, float x1, float y1, Color c, float e) { using (var p = new Pen(c, e)) g.DrawRectangle(p, x0, y0, x1 - x0, y1 - y0); }
    static void Brilho(float x0, float y0, float x1, float y1, Color c, float raio)
    {
        for (int i = 8; i >= 1; i--) {
            float e = raio * i / 8f;
            using (var p = new Pen(Color.FromArgb(10 + (8 - i) * 9, c), 2f)) g.DrawRectangle(p, x0 - e, y0 - e, x1 - x0 + 2 * e, y1 - y0 + 2 * e);
        }
    }

    // Texto: x = esquerda (alin 0), centro (1) ou direita (2); cy = meio das maiusculas.
    static void Txt(string s, FontFamily f, float em, Color c, float x, float cy, int alin)
    {
        using (var fo = new Font(f, em, FontStyle.Regular, GraphicsUnit.Pixel))
        using (var br = new SolidBrush(c)) {
            SizeF t = g.MeasureString(s, fo, PointF.Empty, StringFormat.GenericTypographic);
            float asc = em * f.GetCellAscent(FontStyle.Regular) / f.GetEmHeight(FontStyle.Regular);
            float cap = em * 0.70f;
            float px = alin == 0 ? x : alin == 1 ? x - t.Width / 2 : x - t.Width;
            g.DrawString(s, fo, br, px, cy - asc + cap / 2, StringFormat.GenericTypographic);
        }
    }
    static float Largura(string s, FontFamily f, float em)
    {
        using (var fo = new Font(f, em, FontStyle.Regular, GraphicsUnit.Pixel)) return g.MeasureString(s, fo, PointF.Empty, StringFormat.GenericTypographic).Width;
    }
    static void Seta(float cx, float cy, float t, Color c, bool direita)
    {
        float d = direita ? 1 : -1;
        using (var br = new SolidBrush(c)) g.FillPolygon(br, new PointF[] { new PointF(cx - d * t * 0.6f, cy - t), new PointF(cx - d * t * 0.6f, cy + t), new PointF(cx + d * t * 0.7f, cy) });
    }
    static void TxtBrilho(string s, FontFamily f, float em, Color c, Color brilho, float x, float cy)
    {
        for (int i = 6; i >= 1; i--)
            for (int a = 0; a < 8; a++) {
                double ang = a * Math.PI / 4;
                Txt(s, f, em, Color.FromArgb(9, brilho), x + (float)Math.Cos(ang) * i * 1.4f, cy + (float)Math.Sin(ang) * i * 1.4f, 0);
            }
        Txt(s, f, em, c, x, cy, 0);
    }

    static void Imagem(Bitmap b, float x, float y, float w, float h, float alfa)
    {
        var cm = new ColorMatrix(); cm.Matrix33 = alfa;
        var ia = new ImageAttributes(); ia.SetColorMatrix(cm);
        g.DrawImage(b, new Rectangle((int)x, (int)y, (int)w, (int)h), 0, 0, b.Width, b.Height, GraphicsUnit.Pixel, ia);
    }

    static void Engrenagem(float cx, float cy, float r, Color c)
    {
        var path = new GraphicsPath();
        int n = 8;
        PointF[] pts = new PointF[n * 4];
        for (int i = 0; i < n; i++) {
            double a = i * 2 * Math.PI / n;
            double[] angs = { a - 0.30, a - 0.17, a + 0.17, a + 0.30 };
            double[] rs = { r * 0.78, r, r, r * 0.78 };
            for (int k = 0; k < 4; k++) pts[i * 4 + k] = new PointF(cx + (float)(Math.Cos(angs[k]) * rs[k]), cy + (float)(Math.Sin(angs[k]) * rs[k]));
        }
        path.AddPolygon(pts);
        path.AddEllipse(cx - r * 0.34f, cy - r * 0.34f, r * 0.68f, r * 0.68f);
        path.FillMode = FillMode.Alternate;
        using (var br = new SolidBrush(c)) g.FillPath(br, path);
    }
    static void Lista(float cx, float cy, float t, Color c)
    {
        for (int i = 0; i < 3; i++) {
            float y = cy - t * 0.62f + i * t * 0.62f;
            Ret(cx - t, y - t * 0.13f, cx - t * 0.70f, y + t * 0.13f, c);
            Ret(cx - t * 0.56f, y - t * 0.13f, cx + t, y + t * 0.13f, c);
        }
    }
    static void Coroa(float cx, float cy, float t, Color c)
    {
        PointF[] p = {
            new PointF(cx - t, cy + t * 0.55f), new PointF(cx - t * 1.05f, cy - t * 0.45f), new PointF(cx - t * 0.5f, cy + t * 0.05f),
            new PointF(cx, cy - t * 0.75f), new PointF(cx + t * 0.5f, cy + t * 0.05f), new PointF(cx + t * 1.05f, cy - t * 0.45f),
            new PointF(cx + t, cy + t * 0.55f) };
        using (var br = new SolidBrush(c)) g.FillPolygon(br, p);
        Ret(cx - t, cy + t * 0.62f, cx + t, cy + t * 0.82f, c);
    }
    static void Mais(float cx, float cy, float t, Color c)
    {
        Ret(cx - t, cy - t * 0.22f, cx + t, cy + t * 0.22f, c);
        Ret(cx - t * 0.22f, cy - t, cx + t * 0.22f, cy + t, c);
    }
    static void Tecla(float x0, float y0, float x1, float y1)
    {
        using (var br = new LinearGradientBrush(new PointF(0, y0), new PointF(0, y1), C(255, 236, 236, 236), C(255, 160, 160, 160))) g.FillRectangle(br, x0, y0, x1 - x0, y1 - y0);
        Borda(x0, y0, x1, y1, C(255, 90, 90, 90), 1.5f);
        float cy = (y0 + y1) / 2, cx = (x0 + x1) / 2;
        using (var br = new SolidBrush(C(255, 20, 20, 20))) {
            g.FillPolygon(br, new PointF[] { new PointF(cx - 18, cy), new PointF(cx - 6, cy - 9), new PointF(cx - 6, cy + 9) });
            g.FillRectangle(br, cx - 7, cy - 3.5f, 22, 7);
        }
    }

    public static void Gerar(string fundo, string ui, string fontes, string saida, string papel)
    {
        bool host = papel != "convidado";
        var pfc = new PrivateFontCollection();
        pfc.AddFontFile(Path.Combine(fontes, "DINCondensedTT.ttf"));
        pfc.AddFontFile(Path.Combine(fontes, "ProximaNovaLtCyr.ttf"));
        foreach (var f in pfc.Families) { if (f.Name.StartsWith("DIN")) din = f; else pro = f; }
        var cjk = new FontFamily("Microsoft YaHei");

        // fundo: print 1280x720 da Options_Game; cobre o titulo/selo, a lista e o que sobra da moldura nativa
        var b = new Bitmap(fundo);
        Interpolar(b, 56, 300, 52, 118);              // selo e titulo nativos
        CobrirLinhas(b, 60, 762, 118, 166, 116, 0.6f); // faixa de cima da moldura
        CobrirColunas(b, 60, 108, 118, 520, 58);       // lado esquerdo
        CobrirColunas(b, 712, 764, 118, 236, 766);     // direita, acima do painel
        CobrirLinhas(b, 60, 764, 505, 520, 522, 0.0f); // baixo
        CobrirColunas(b, 40, 175, 610, 655, 36);       // VOLTAR nativo (o mod o move para a posicao da referencia)

        var tela = new Bitmap(1672, 941);
        g = Graphics.FromImage(tela);
        g.SmoothingMode = SmoothingMode.AntiAlias; g.InterpolationMode = InterpolationMode.HighQualityBicubic;
        g.TextRenderingHint = TextRenderingHint.AntiAliasGridFit;
        g.DrawImage(b, 0, 0, 1672, 941);

        Color creme = C(255, 255, 228, 176), ouro = C(255, 255, 196, 64), laranja = C(255, 255, 140, 30);
        Color cinzaBorda = C(255, 128, 128, 128), branco = C(255, 240, 236, 228), verde = C(255, 112, 218, 84);

        // titulo (no jogo e o tf_header nativo, movido e ampliado) + (titulo chines)
        TxtBrilho("CO-OP MODE", din, 58, creme, laranja, 136, 143);
        TxtBrilho("\u5408\u4F5C\u6A21\u5F0F", cjk, 50, creme, laranja, 392, 141);   // titulo chines

        // abas
        Ret(136, 209, 932, 299, C(165, 14, 11, 10));
        Borda(136, 209, 932, 299, C(255, 96, 94, 92), 1.5f);
        string[] abas = { "LOBBY", "OPTIONS", "INVITE FRIENDS", "FRIEND LIST" };
        var amigo = Dds(Path.Combine(ui, "ICON_SOCIALHUB_AVATARFRIEND.dds"));
        var eu = Dds(Path.Combine(ui, "ICON_SOCIALHUB_AVATARPLAYER.dds"));
        for (int i = 0; i < 4; i++) {
            float x0 = 138 + i * 198.5f, x1 = x0 + 192, cx = (x0 + x1) / 2;
            bool ativa = i == 0;
            if (ativa) {
                Brilho(x0, 213, x1, 294, laranja, 9);
                using (var br = new LinearGradientBrush(new PointF(0, 213), new PointF(0, 294), C(235, 92, 50, 12), C(235, 40, 22, 8))) g.FillRectangle(br, x0, 213, x1 - x0, 81);
                Borda(x0, 213, x1, 294, ouro, 2.6f);
                using (var br = new SolidBrush(ouro)) g.FillPolygon(br, new PointF[] { new PointF(cx - 7, 294), new PointF(cx + 7, 294), new PointF(cx, 302) });
            }
            Color ci = ativa ? C(255, 255, 236, 200) : C(255, 196, 192, 188);
            if (i == 0) Imagem(amigo, cx - 24, 218, 48, 48, 1f);
            if (i == 1) Engrenagem(cx, 240, 17, ci);
            if (i == 2) { Imagem(eu, cx - 24, 217, 48, 48, 0.85f); Mais(cx + 14, 249, 7, ci); }
            if (i == 3) Lista(cx, 240, 16, ci);
            Txt(abas[i], din, 24, ci, cx, 273, 1);
        }

        // painel (lista e coluna da direita)
        using (var br = new LinearGradientBrush(new PointF(0, 302), new PointF(0, 663), C(165, 22, 15, 12), C(165, 12, 9, 8))) g.FillRectangle(br, 140, 302, 1128, 361);
        Borda(140, 302, 1268, 663, cinzaBorda, 1.6f);
        using (var p = new Pen(C(150, 70, 64, 58), 1.2f)) g.DrawLine(p, 905, 322, 905, 650);

        Txt("PLAYERS (2/2)", din, 27, branco, 170, 332, 0);
        string[] nomes = { "ThiagoBR", "Player2" };
        for (int i = 0; i < 2; i++) {
            float cy = 377 + i * 48;
            bool minha = host ? i == 0 : i == 1;
            if (minha) {
                Brilho(163, cy - 20, 866, cy + 20, laranja, 7);
                Ret(163, cy - 20, 866, cy + 20, C(200, 48, 30, 10));
                Borda(163, cy - 20, 866, cy + 20, ouro, 2.4f);
            }
            if (i == 0) Coroa(185, cy - 1, 11, ouro);
            Txt(nomes[i], din, 24, branco, 215, cy, 0);
            if (i == 0) Txt("HOST", din, 24, C(255, 255, 190, 70), 510, cy, 0);
            else Txt(host ? "READY" : "NOT READY", din, 24, host ? verde : C(255, 150, 146, 140), 510, cy, 0);
            Txt("PING: " + (i == 0 ? "16" : "48"), din, 24, verde, 630, cy, 0);
        }

        string[] rot = { "GAME MODE", "MAP", "PLAYERS NEEDED", host ? "SAVE" : "CHARACTER" };
        string[] val = { "FREE MODE", "NIGHT MARKET CHASE", "2 / 2", host ? "AUTOSAVE" : "JACKIE MA" };
        float[] ys = { 359, 408, 455, 502 };
        for (int i = 0; i < 4; i++) {
            Txt(rot[i], din, 22, C(255, 206, 198, 186), 937, ys[i], 0);
            if (i == 3) {
                Color cs = C(255, 255, 220, 150);
                Txt(val[i], din, 22, cs, 1214, ys[i], 2);
                Seta(1230, ys[i], 6, cs, true);
                Seta(1214 - Largura(val[i], din, 22) - 16, ys[i], 6, cs, false);
            } else Txt(val[i], din, 22, C(255, 236, 230, 220), 1237, ys[i], 2);
        }

        // botoes
        string b1 = host ? "START GAME" : "READY";
        Brilho(930, 540, 1245, 592, laranja, 9);
        Ret(930, 540, 1245, 592, C(215, 26, 16, 8));
        Borda(930, 540, 1245, 592, ouro, 2.6f);
        Txt(b1, din, 34, C(255, 255, 206, 96), 1087.5f, 566, 1);
        Ret(930, 604, 1245, 648, C(170, 38, 36, 34));
        Borda(930, 604, 1245, 648, C(255, 108, 106, 104), 1.5f);
        Txt("LEAVE LOBBY", din, 27, C(255, 170, 168, 164), 1087.5f, 626, 1);

        // VOLTAR (barra de ajuda nativa, movida)
        Tecla(131, 812, 206, 845);
        Txt("BACK", din, 24, C(255, 230, 230, 230), 216, 830, 0);

        tela.Save(saida, ImageFormat.Png);
    }
}
'@
[MockTelaCoop]::Gerar($fundo, $ui, $fontes, $saida, $papel)
